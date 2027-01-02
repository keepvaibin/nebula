// The native game's host: loads the game module (smg_game.dll), gives it
// Nebula's services (nebula_game_api.h) and runs it. Built three ways:
//   - nebula_native_host (native/CMakeLists.txt): headless. Records are dropped as they arrive; audio is paced but not
//     played; no remotes connect.
//   - Nebula (the top-level build, NEBULA_HOST_RENDERER): the records go to Nebula's D3D12 renderer.
//   - On SDL platforms (platform/sdl, NEBULA_HOST_SDL): the same with the Vulkan renderer, SDL's window, sound and
//     input; on Android SDL's activity calls SDL_main.
//
//   <host> --pak <game.pak> --saves <dir> [--module <smg_game.dll>] [--seconds N] (docs/using-nebula/command-line-arguments.md)
#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"
#include "galaxy/windows_paths.h"
#include "galaxy/windows_child.h"
#include "run_sibling_win32.h"
#endif
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
#include <dwmapi.h>
#endif
#include "galaxy/frame_phase.h"
#include "galaxy/math/slot_phase.h"
#include "galaxy/render/display_outputs.h"
#include "galaxy/render/present_slots.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/xr_bridge.h"
#include "galaxy/profiled_threads.h"
#include "galaxy/signal_stack.h"
#include "galaxy/whole_lines.h"
#include "galaxy/render/detail_governor.h"
#include "galaxy/render/present_clock.h"
#include <nebula_cooked_texture.h>
#include <nebula_game_api.h>
#include <nebula_state_budget.h>

#include "galaxy/atomic_file.h"
#include "galaxy/luma_assets_service.h"
#include "galaxy/luma_audio_service.h"
#include "galaxy/luma_capture_service.h"
#include "galaxy/launch_args.h"
#include "galaxy/dev_session.h"
#include "galaxy/host_extension.h"
#include "galaxy/path_text.h"
#include "galaxy/platform_paths.h"
#include "galaxy/game_step.h"
#include "galaxy/worker_pool.h"
#include "galaxy/asset_store.h"
#include "galaxy/async_read.h"
#include "galaxy/save_files.h"
#include "galaxy/session_saves.h"
#include "galaxy/crash_folder.h"
#include "galaxy/crash_report.h"
#include "galaxy/game_module.h"
#include "galaxy/luma_guard_host.h"
#include <luma_guard.h>
#include "galaxy/luma_system_platform.h"
#include "galaxy/live_pause.h"
#include "message_text.h"
#if defined(_WIN32)
#include "crash_watch.h"
#endif
#if (defined(NEBULA_HOST_RENDERER) && defined(_WIN32)) || (defined(NEBULA_HOST_SDL) && !defined(__ANDROID__) && !defined(NEBULA_HOST_APPLE))
#include "galaxy/hidden_start.h"
#endif
#include "galaxy/desktop_window.h"
#include "galaxy/discord_presence.h"
#include "galaxy/recomp_achievements.h"
#include "galaxy/mii_formats.h"
#include "galaxy/mii_import.h"
#include "galaxy/luma_fs_service.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/luma_mods_service.h"
#include "galaxy/mod_support.h"
#include "galaxy/mod_consent.h"
#include "galaxy/launch_payload.h"
#include "galaxy/mod_stack.h"
#include "galaxy/mods.h"
#include "galaxy/mod_crash.h"
#include <luma_input.h>
#include <luma_refs.h>
#include "galaxy/render/desktop_display.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/os_hdr.h"
#include "galaxy/mod_log.h"
#include "galaxy/mod_screens.h"
#include "galaxy/mod_start_check.h"
#include "galaxy/one_game.h"
#include "galaxy/mod_plugins.h"
#include "galaxy/render/mod_post.h"
#include "galaxy/render/mod_shaders.h"
#include "galaxy/render/program_table.h"
#include "galaxy/pointer_control.h"
#if defined(_WIN32)
// Thread naming and the stack guarantee (ST4): every host build's threads, the plain host's crash writer among them.
#include "galaxy/windows_power.h"
#endif
#include "galaxy/ui/safe_area.h"
#if defined(NEBULA_HOST_RENDERER)
#include "galaxy/display_aspect.h"
#include "../../runtime/src/rt_game_bridge.h"  // the ray-tracing record taken with each frame list (svc_submit_frame)
#include "galaxy/render/rt/rt_fluid_stage.h"
#include "galaxy/render/rt/rt_stage.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/pacing_recorder.h"
#include "galaxy/benchmark.h"
#include "galaxy/ui/benchmark_menu.h"
#include "galaxy/ui/device_sign.h"
#include "galaxy/pad_battery.h"
#include "galaxy/ui/menu_steps.h"
#include "galaxy/ui/hdr_calibration.h"
#include "galaxy/ui/settings_benchmark_page.h"
#include "galaxy/ui/settings_diff.h"
#include "galaxy/ui/settings_threads.h"
#if defined(NEBULA_DIAG_REPORTS)
#include "galaxy/connectivity.h"
#include "galaxy/diag_report.h"
#endif
#include "galaxy/frame_timeline.h"
#include "galaxy/input/co_star.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input/mod_actions.h"
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
#include "galaxy/controller_hid.h"
#include "galaxy/input/crash_choice.h"
#include <Xinput.h>
#endif
#include "galaxy/render_api.h"
#include "galaxy/render/movie_playback.h"
#include "galaxy/native_audio.h"
#include "galaxy/game_paths.h"
#include "galaxy/native_input.h"
#include "galaxy/loss_report.h"
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
#include "galaxy/render/host_window_win32.h"
#include "galaxy/render/renderer_check.h"
#endif
#include "galaxy/perf_hint.h"
#include "galaxy/power_policy.h"
#include "galaxy/input/controls_engine.h"
#include "galaxy/input/spin_hold.h"
#include "galaxy/input/wiimote_motion.h"
#include "galaxy/achievements.h"
#include "galaxy/achievement_hook.h"
#include "galaxy/retro_achievements.h"
#include "galaxy/stats.h"
#if (defined(_WIN32) && !defined(NEBULA_HOST_SDL)) || defined(__ANDROID__) || defined(NEBULA_HOST_NATIVE_APPLE)
// A real Wii Remote (wiimote_hid.h): over Windows HID, on a DolphinBar through Android's USB host, or through a Mac's
// HID manager (wiimote_link_apple.mm).
#define NEBULA_REAL_WIIMOTE 1
#include "galaxy/input/wiimote_input.h"
#include "galaxy/input/wiimote_motion_pointer.h"
#include "galaxy/wiimote_hid.h"
#endif
#include "galaxy/runtime_settings.h"
#include "galaxy/speaker_law.h"
#include "galaxy/render/galaxy_select.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/texture_store.h"
#if defined(NEBULA_HOST_RENDERER)
#include "luma_system_host.h"
#include "galaxy/render/rt/rt_active.h"
#include "render/core/frame_core.h"
#include "galaxy/ui/launcher.h"
#include "galaxy/ui/launcher_model.h"
#if defined(NEBULA_UPDATE_CHECK)
#include "galaxy/update.h"
#endif
#endif
#include "galaxy/bounded_call.h"
#include "galaxy/save_transfer.h"
#include <nebula_frame_list.h>
#include <nebula_model.h>
#include "galaxy/render/texture_pack.h"
#if defined(NEBULA_HOST_D3D12)
#endif

#if defined(_WIN32)
#include <crtdbg.h>
#else
#include "galaxy/virtual_keys.h"
#endif
#endif
// Every host, the headless one too.
#include "galaxy/content_viewport.h"
#include "galaxy/platform_time.h"
#include "galaxy/frame_due.h"
#include "galaxy/vsync_grid.h"
#include "galaxy/first_start_note.h"
#include "galaxy/load_wait.h"
#include "galaxy/start_watch.h"
#include "galaxy/precise_wait.h"
#if !defined(NEBULA_HOST_RENDERER)
namespace galaxy::host {
// The headless host gives the platform no performance hints.
struct ThreadWork {
    const char* name;
    std::int64_t cpu_ns;
};
inline void perf_hint_add_current_thread(const char*) noexcept {}
inline void perf_hint_set_target(int64_t) noexcept {}
inline void perf_hint_busy(bool) noexcept {}
inline int64_t perf_hint_frame_done() noexcept { return 0; }
inline std::size_t perf_hint_last_work(ThreadWork*, std::size_t) noexcept { return 0; }
inline bool perf_hint_on_battery() noexcept { return false; }
inline void perf_hint_workload_spike(const char*) noexcept {}
}  // namespace galaxy::host
#endif
#if defined(NEBULA_HOST_SDL)
#include "sdl_host.h"

// The host of platform/apple gives the same services without SDL.
#if !defined(NEBULA_HOST_NATIVE_APPLE)
#include <SDL3/SDL_main.h>
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#include <SDL3/SDL_video.h>  // the start check's window size (P-345)
#endif
#endif
#if defined(NEBULA_HOST_APPLE)
#include "apple_host.h"
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include "ios_host.h"

#include <os/proc.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "galaxy/thread_stack.h"
#include "galaxy/thread_wait.h"

#if defined(_WIN32)
#include <shellapi.h>
#include <intrin.h>
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <malloc.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#endif
#include <sys/wait.h>
#endif
#include "cpu_level_x86.h"

namespace fs = std::filesystem;

namespace {

using Clock = std::chrono::steady_clock;

// Sleeps until `when` on a high-resolution waitable timer (Windows 10 1803+; the scheduler tick otherwise), so the
// frame, the audio interface and the remotes keep their periods to well under a millisecond.
[[maybe_unused]] void sleep_until_precise(Clock::time_point when) {  // the Windows frame loop's
#if defined(_WIN32)
    thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                       TIMER_ALL_ACCESS);
    const auto now = Clock::now();
    if (when <= now) {
        return;
    }
    if (timer == nullptr) {
        std::this_thread::sleep_until(when);
        return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>((std::chrono::duration_cast<std::chrono::nanoseconds>(when - now).count() + 99) / 100);
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    WaitForSingleObject(timer, INFINITE);
#else
    std::this_thread::sleep_until(when);
#endif
}
const Clock::time_point kStart = Clock::now();

std::string utf8_of(const fs::path& path) {
    return galaxy::path_text(path);
}

// The line goes to the log by its writer's thread (galaxy/whole_lines.h): the game thread, a caller, never waits on
// the log's disk. A process that ends other than by returning from main flushes it first (whole_lines::flush).
void log_line(const char* tag, const char* text) {
    const double t = std::chrono::duration<double>(Clock::now() - kStart).count();
    char stamp[32];
    const int stamped = std::snprintf(stamp, sizeof(stamp), "[%9.3f] ", t);
    const std::size_t stamp_size = stamped > 0 ? static_cast<std::size_t>(stamped) : 0u;
    std::string line;
    line.reserve(stamp_size + std::strlen(tag) + std::strlen(text) + 2u);
    line.append(stamp, stamp_size).append(tag).append(1, ' ').append(text).append(1, '\n');
    galaxy::whole_lines::write(stdout, line.data(), line.size());
    galaxy::extensions::log_line(tag, text);
}

#if !defined(_WIN32)
// A crash report line from a fault handler (luma_guard_host.h set_crash_line): log_line's form with write only.
void crash_line_from_signal(const char* tag, const char* text) noexcept {
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - kStart).count();
    char line[640];
    std::size_t at = 0;
    const auto add = [&](char c) {
        if (at + 1 < sizeof(line)) line[at++] = c;
    };
    char digits[24];
    int n = 0;
    for (long long s = ms / 1000; n == 0 || s != 0; s /= 10) digits[n++] = static_cast<char>('0' + s % 10);
    add('[');
    for (int pad = n; pad < 5; ++pad) add(' ');
    while (n > 0) add(digits[--n]);
    add('.');
    add(static_cast<char>('0' + ms / 100 % 10));
    add(static_cast<char>('0' + ms / 10 % 10));
    add(static_cast<char>('0' + ms % 10));
    add(']');
    for (const char* parts[] = {" ", tag, " ", text}; const char* part : parts) {
        for (; part != nullptr && *part != '\0'; ++part) add(*part);
    }
    add('\n');
    (void)!write(1, line, at);
}
#endif

// The start, step by step ("boot:" lines, milliseconds from the process's creation): the black screen before the
// title is their sum.
void boot_mark(const char* step) {
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - kStart).count();
#if defined(_WIN32)
    FILETIME created{}, exited{}, kernel{}, user{}, now{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        ::galaxy::win::precise_system_time(&now);
        const auto ticks = [](const FILETIME& f) {
            return static_cast<double>((static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime);
        };
        ms = (ticks(now) - ticks(created)) / 1.0e4;
    }
#endif
    char text[128];
    std::snprintf(text, sizeof(text), "%s at %.0f ms", step, ms);
    log_line("boot:", text);
}

// Crash reports (galaxy/crash_report.h): why Nebula stopped, as a code with what to do. What the failing thread knew,
// kept for the report (gathered on that thread: its activity is its own).
galaxy::crash::Facts gCrashFacts;
char gCrashText[1024];
char gCrashActivityFile[512];
char gCrashModRead[640];
[[maybe_unused]] char gCrashPlugin[128];  // the Windows crash report's
[[maybe_unused]] char gCrashForeignModule[galaxy::crash::kCrashPathChars];

// On the failing thread: what it knows, into fixed buffers. The pads' rumble is stopped by the report's writer
// (report_crash_facts), not here: its HID writes take locks the failing thread may hold (ST3).
void gather_crash_facts(galaxy::crash::Facts::Kind kind, const char* text, bool in_game = false,
                        bool stack_overflow = false) noexcept {
    // While mods change the game: the crash record for the next start (mod_crash.h). The mod is named after, when it
    // can be (note_crash_plugin).
    galaxy::mod_crash::write(nullptr);
    std::snprintf(gCrashText, sizeof(gCrashText), "%s", text != nullptr ? text : "");
    gCrashFacts.kind = kind;
    gCrashFacts.in_game = in_game;
    gCrashFacts.stack_overflow = stack_overflow;
    gCrashFacts.text = gCrashText;
    gCrashFacts.activity = galaxy::crash::current_activity(gCrashActivityFile, sizeof(gCrashActivityFile));
    gCrashFacts.activity_file = gCrashActivityFile;
    double seconds = -1.0;
    if (galaxy::crash::last_mod_read(gCrashModRead, sizeof(gCrashModRead), &seconds)) {
        gCrashFacts.last_mod_read = gCrashModRead;
        gCrashFacts.last_mod_seconds = seconds;
    }
    gCrashFacts.mods_change_game = galaxy::crash::session_mods_change_game();
}

// Crash dumps and reports: --crash-dumps, else crashes\ in Nebula's data folder for the player's executable (Windows' and
// the Linux SDL host's) and crashes\ in the working directory for the headless host (galaxy/crash_folder.h).
fs::path crash_folder() {
#if (defined(_WIN32) && defined(NEBULA_HOST_RENDERER)) || \
    (defined(NEBULA_HOST_SDL) && defined(__linux__) && !defined(__ANDROID__))
    constexpr bool kPlayersProgram = true;
#else
    constexpr bool kPlayersProgram = false;
#endif
    return ::galaxy::crash::crash_folder_for(::galaxy::launch_args().crash_dumps,
                                             kPlayersProgram ? ::galaxy::nebula_data_directory() : fs::path{}, kPlayersProgram);
}

// Started by a script or a terminal that reads what it writes (MODQA-004): its stdout a pipe, a file or a console (on
// Windows, not NUL), or --console-log 1. A start from a shortcut, the Start menu, a file manager or a desktop entry has
// none of these.
bool output_is_read() {
    if (::galaxy::launch_args().console_log) return true;
#if defined(_WIN32)
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return false;
    const DWORD type = GetFileType(out);
    DWORD mode = 0;
    return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK || (type == FILE_TYPE_CHAR && GetConsoleMode(out, &mode) != 0);
#else
    struct stat facts {};
    return isatty(STDOUT_FILENO) != 0 || (fstat(STDOUT_FILENO, &facts) == 0 && S_ISFIFO(facts.st_mode));
#endif
}

// The player sees the report; a hidden start (a test), a start whose output a script or terminal reads (the report is
// in its log lines there, and no window waits on it) and the headless host keep it in its file.
bool crash_dialog_wanted() {
#if defined(NEBULA_HOST_RENDERER) || defined(NEBULA_HOST_SDL)
    return !::galaxy::launch_args().started_hidden && !output_is_read();
#else
    return false;
#endif
}

FILE* open_for_writing(const fs::path& file) {
#if defined(_WIN32)
    return _wfopen(file.c_str(), L"wb");
#else
    return std::fopen(file.c_str(), "wb");
#endif
}

#if defined(NEBULA_HOST_RENDERER)
// The unlocks and counts waiting out their write delay (galaxy::achievements 0.25 s, galaxy::stats 1.5 s) are written before a
// process ends the hard way (a crash, a fatal error). On a thread of its own and waited for at most `wait_ms`, on every
// platform: the thread that failed may hold the lock of one of them, and the report must not wait on it for ever.
void flush_progress() {
    galaxy::achievements::flush();
    galaxy::retro::flush();
    galaxy::stats::flush();
}
galaxy::BoundedCall gFlushProgress{flush_progress};
void flush_progress_bounded(unsigned wait_ms) {
    if (!galaxy::call_bounded(gFlushProgress, wait_ms)) {
        log_line("host:", "the achievements and stats were not all written: their writer waited past its time");
    }
}
#endif

#if defined(_WIN32)
// The crash folder in a fixed buffer, taken when the reporter starts (crash_folder() makes its path on the heap, which
// the thread that failed may hold the lock of).
wchar_t gCrashFolder[galaxy::crash::kCrashPathChars];
LONG gCrashFiles = 0;  // the reports this process wrote with no dump beside them: each name carries its count

const wchar_t* crash_folder_fixed() {
    if (gCrashFolder[0] == L'\0') {
        std::size_t at = 0;
        if (!galaxy::crash::append_whole(gCrashFolder, std::size(gCrashFolder), &at, crash_folder().wstring().c_str())) {
            gCrashFolder[0] = L'\0';
        }
    }
    return gCrashFolder;
}

// The folders a crash tells Nebula's modules and Windows' by (note_foreign_module), in fixed buffers as gCrashFolder is.
wchar_t gNebulaFolder[galaxy::crash::kCrashPathChars];
wchar_t gDataFolder[galaxy::crash::kCrashPathChars];
wchar_t gWindowsFolder[MAX_PATH];

void keep_module_folders() {
    const auto keep = [](wchar_t (&out)[galaxy::crash::kCrashPathChars], const fs::path& folder) {
        std::size_t at = 0;
        if (!galaxy::crash::append_whole(out, std::size(out), &at, folder.wstring().c_str())) out[0] = L'\0';
    };
    const DWORD length = GetModuleFileNameW(nullptr, gNebulaFolder, static_cast<DWORD>(std::size(gNebulaFolder)));
    keep(gNebulaFolder, length < std::size(gNebulaFolder) ? fs::path(std::wstring(gNebulaFolder, length)).parent_path() : fs::path());
    keep(gDataFolder, ::galaxy::nebula_data_directory());
    if (GetSystemWindowsDirectoryW(gWindowsFolder, MAX_PATH) >= MAX_PATH) gWindowsFolder[0] = L'\0';
}

// The file name in `path` (after its last separator).
const wchar_t* file_name_of(const wchar_t* path) {
    const wchar_t* name = path;
    for (const wchar_t* at = path; *at != L'\0'; ++at) {
        if (*at == L'\\' || *at == L'/') name = at + 1;
    }
    return name;
}

// `folder` and every folder above it made, one level at a time, with no heap.
void make_folders(const wchar_t* folder) {
    wchar_t part[galaxy::crash::kCrashPathChars];
    std::size_t at = 0;
    if (!galaxy::crash::append_whole(part, std::size(part), &at, folder)) return;
    for (std::size_t i = 3; i < at; ++i) {  // past "C:\"
        if (part[i] == L'\\' || part[i] == L'/') {
            const wchar_t kept = part[i];
            part[i] = L'\0';
            (void)CreateDirectoryW(part, nullptr);
            part[i] = kept;
        }
    }
    (void)CreateDirectoryW(part, nullptr);
}

// gCrashFacts as a report: its code logged, its text written beside `dump` (or as nebula-<time>.txt in the crash
// folder) and, for the player and when `show` asks, shown by a new instance of this executable (this process may be
// what failed; it ends right after). From the crash writer's thread, in fixed buffers: no heap but log_line's (ST3).
// The rumble is stopped here, off the thread that failed.
void report_crash_facts(const wchar_t* dump, bool show = true) {
#if defined(NEBULA_HOST_RENDERER)
    galaxy::host::stop_all_rumble();
#endif
    const galaxy::crash::Report report = galaxy::crash::classify(gCrashFacts);
    char line[galaxy::crash::kCrashPathChars * 3u + 32u];
    std::snprintf(line, sizeof(line), "%s %s", report.code, report.title);
    log_line("crash:", line);
    static char dump_name[galaxy::crash::kCrashPathChars * 3u];
    dump_name[0] = '\0';
    if (dump != nullptr) (void)galaxy::crash::utf8_of_wide(file_name_of(dump), dump_name, sizeof(dump_name));
    static char technical[1600 + sizeof(dump_name)];
    std::snprintf(technical, sizeof(technical), "%s%s%s%s%s", gCrashText,
                  gCrashFacts.last_mod_read.empty() ? "" : "\nLast file read from a mod: ", gCrashModRead,
                  dump == nullptr ? "" : "\nDump: ", dump_name);
    static char text[8192];
    const std::size_t length = galaxy::crash::format_report(report, technical, text, sizeof(text));
    // The report's file: the dump's name with .txt, or a name of its own in the crash folder.
    static wchar_t file[galaxy::crash::kCrashPathChars];
    std::size_t at = 0;
    bool named = false;
    if (dump != nullptr) {
        named = galaxy::crash::append_whole(file, std::size(file), &at, dump);
        wchar_t* dot = nullptr;
        for (wchar_t* c = const_cast<wchar_t*>(file_name_of(file)); *c != L'\0'; ++c) {
            if (*c == L'.') dot = c;
        }
        if (dot == nullptr) dot = file + at;
        named = named && static_cast<std::size_t>(dot - file) + 5u <= std::size(file);
        if (named) std::wmemcpy(dot, L".txt", 5u);
    } else {
        const wchar_t* folder = crash_folder_fixed();
        make_folders(folder);
        SYSTEMTIME now;
        GetLocalTime(&now);
        const galaxy::crash::DumpStamp stamp{now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds};
        wchar_t name[96];
        named = folder[0] != L'\0' &&
                galaxy::crash::dump_file_name(name, std::size(name), L"nebula", stamp, GetCurrentProcessId(),
                                              static_cast<unsigned>(InterlockedIncrement(&gCrashFiles)), L".txt") &&
                galaxy::crash::append_whole(file, std::size(file), &at, folder) &&
                galaxy::crash::append_whole(file, std::size(file), &at, L"\\") &&
                galaxy::crash::append_whole(file, std::size(file), &at, name);
    }
    if (!named) {
        log_line("crash:", "no report file: its path is longer than the report's room");
        return;
    }
    const HANDLE out = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        const BOOL wrote = WriteFile(out, text, static_cast<DWORD>(length), &written, nullptr);
        CloseHandle(out);
        static char report_name[galaxy::crash::kCrashPathChars * 3u];
        (void)galaxy::crash::utf8_of_wide(file_name_of(file), report_name, sizeof(report_name));
        std::snprintf(line, sizeof(line), "%s %s", wrote != FALSE && written == length ? "report" : "report cut short:", report_name);
        log_line("crash:", line);
    }
    if (!show || !crash_dialog_wanted()) return;
#if defined(NEBULA_HOST_RENDERER)
    static wchar_t exe[galaxy::crash::kCrashPathChars];
    const DWORD exe_length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    static wchar_t command[galaxy::crash::kCrashPathChars * 2u + 32u];
    std::size_t used = 0;
    if (exe_length != 0u && exe_length < std::size(exe) && galaxy::crash::append_whole(command, std::size(command), &used, L"\"") &&
        galaxy::crash::append_whole(command, std::size(command), &used, exe) &&
        galaxy::crash::append_whole(command, std::size(command), &used, L"\" --crash-report \"") &&
        galaxy::crash::append_whole(command, std::size(command), &used, file) &&
        galaxy::crash::append_whole(command, std::size(command), &used, L"\"")) {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(exe, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
    }
#endif
}
#else
// gCrashFacts as a report: its code logged, its text written beside `dump` (or as nebula-<time>.txt in the crash
// folder) and, for the player, shown in a message box here (the SDL hosts).
void report_crash_facts(const fs::path& dump) {
    const galaxy::crash::Report report = galaxy::crash::classify(gCrashFacts);
    char line[160];
    std::snprintf(line, sizeof(line), "%s %s", report.code, report.title);
    log_line("crash:", line);
    char technical[1600];
    std::snprintf(technical, sizeof(technical), "%s%s%s%s%s", gCrashText,
                  gCrashFacts.last_mod_read.empty() ? "" : "\nLast file read from a mod: ", gCrashModRead,
                  dump.empty() ? "" : "\nDump: ", dump.empty() ? "" : utf8_of(dump.filename()).c_str());
    static char text[8192];
    const std::size_t length = galaxy::crash::format_report(report, technical, text, sizeof(text));
    std::error_code error;
    fs::path file = dump;
    if (file.empty()) {
        const fs::path folder = crash_folder();
        fs::create_directories(folder, error);
        const auto stamp = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        char name[64];
        std::strftime(name, sizeof(name), "nebula-%Y%m%d-%H%M%S.txt", std::localtime(&stamp));
        file = folder / name;
    } else {
        file.replace_extension(".txt");
    }
    if (FILE* out = open_for_writing(file)) {
        std::fwrite(text, 1, length, out);
        std::fclose(out);
        std::snprintf(line, sizeof(line), "report %s", utf8_of(file.filename()).c_str());
        log_line("crash:", line);
    }
    if (!crash_dialog_wanted()) return;
#if defined(NEBULA_HOST_SDL)
    const std::string_view shown(text, length);
    const std::size_t technical_at = shown.find("\nTechnical details:");
    const std::string message(shown.substr(0, technical_at));
    galaxy::sdl::show_fatal(message.c_str());
#endif
}
#endif

// A wait of the game thread on the host's side: named for the watchdog (galaxy/thread_wait.h), and by its own line when it
// took a second or more. A length of time only, so steady_clock.
class HostWait {
public:
    explicit HostWait(const char* what) noexcept : named_(what), what_(what), began_(Clock::now()) {}
    HostWait(const HostWait&) = delete;
    HostWait& operator=(const HostWait&) = delete;
    ~HostWait() {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began_).count();
        if (ms >= 1000) {
            char text[160];
            std::snprintf(text, sizeof(text), "stage: %s took %lld ms", what_, static_cast<long long>(ms));
            log_line("host:", text);
        }
    }

private:
    galaxy::NamedWait named_;
    const char* what_;
    Clock::time_point began_;
};

[[noreturn]] void die(const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    log_line("fatal:", text);
    galaxy::whole_lines::flush();
    gather_crash_facts(galaxy::crash::Facts::Kind::Startup, text);
    report_crash_facts({});
#if defined(NEBULA_HOST_RENDERER)
    flush_progress_bounded(1500u);
#endif
    galaxy::whole_lines::flush();
    std::_Exit(3);
}

// The module's entry points.
struct Module {
    decltype(&nebula_game_attach) attach;
    decltype(&nebula_game_run) run;
    void* module;
    decltype(&nebula_game_sound_frame) audio_tick;
    decltype(&nebula_game_mii_valid) mii_valid;
    decltype(&nebula_game_mii_changed) mii_changed;
};
Module gModule;

// Progress counters for the host's log.
std::atomic<uint32_t> gFileReads{0};
std::atomic<uint32_t> gSaveOps{0};
std::atomic<uint32_t> gSoundBlocks{0};
std::atomic<uint32_t> gSoundSubframes{0};
std::atomic<uint32_t> gSceneBegins{0};
// The game frame running (frame_begun): it numbers the frame lists the game submits.
std::atomic<uint32_t> gGameFrames{0};
// The frame running shows the game's picture, not black (frame_begun; NebulaFrameClock::show, committed at a frame's
// start): its list is shown as it arrives (svc_submit_frame).
std::atomic<bool> gFrameShowsPicture{false};

void* find_optional_symbol(void* module, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(module), name));
#else
    return dlsym(module, name);
#endif
}

void* find_symbol(void* module, const char* name) {
    void* p = find_optional_symbol(module, name);
    if (p == nullptr) {
        die("the game module has no %s", name);
    }
    return p;
}

// A counting build's module (native/coverage_counts.c: coverage, or the profile's training) writes its counts here,
// as the process ends without running the module's exit. No other build has the export.
#if defined(NEBULA_COVERAGE)
extern "C" int __llvm_profile_write_file(void);
#endif

void write_module_counts() {
#if defined(NEBULA_COVERAGE)
    // A coverage build of the host (CMakeLists.txt NEBULA_COVERAGE): its own counts, which its exit would never write.
    __llvm_profile_write_file();
#endif
    if (gModule.module == nullptr) {
        return;
    }
    if (void* const write = find_optional_symbol(gModule.module, "nebula_game_write_counts")) {
        // Where no LLVM_PROFILE_FILE names their file (an Android run): the settings folder's counts/ (coverage_counts.c).
        // The host without a renderer has no settings: its counts go where LLVM_PROFILE_FILE says.
#if defined(NEBULA_HOST_RENDERER)
        std::error_code error;
        const fs::path settings = galaxy::runtime_settings_folder();
        const fs::path counts = settings.empty() ? fs::path() : settings / "counts";
        const bool made = !counts.empty() && (fs::create_directories(counts, error) || fs::is_directory(counts, error));
        reinterpret_cast<int (*)(const char*)>(write)(made ? galaxy::path_text(counts).c_str() : nullptr);
#else
        reinterpret_cast<int (*)(const char*)>(write)(nullptr);
#endif
    }
}

#if defined(_WIN32)
// --diagnostics profile: the game thread (every game thread runs on it) and the threads that add themselves
// (galaxy/profiled_threads.h: the render thread) sampled each millisecond from their start to the run's end (at most 10
// minutes), with their callers, each into the diagnostics folder's <name>-profile-<pid>.txt at exit (the game's
// game-profile-<pid>.txt): the modules loaded ("module <base> <size> <name>"), then a line a sample ("sample t<QPC>" and
// the return addresses, the innermost first; the QPC is the timeline's clock, so a stretch of the timeline picks its
// samples). tools/perf/game_profile.py names the game module's frames from its link map.
namespace game_profile {

constexpr int kDepth = 24;
using Frames = std::array<DWORD64, kDepth>;

// The top of a sampled thread's stack, copied while it is suspended (StackCopy::take) and walked after it resumes.
constexpr std::size_t kStackCopyBytes = 64u * 1024u;
struct StackCopy {
    alignas(16) std::array<std::byte, kStackCopyBytes> bytes;
    std::size_t size = 0u;
};

// A sample's stack from `context`, whose stack pointer (and every value that pointed into the copied range) points
// into `copy`: the walk stops where the copy ends.
int walk(CONTEXT context, const StackCopy& copy, Frames& frames) noexcept {
    int depth = 0;
    const auto low = reinterpret_cast<DWORD64>(copy.bytes.data());
    const DWORD64 high = low + copy.size;
    __try {
        while (depth < kDepth && context.Rip != 0 && context.Rsp >= low && context.Rsp + 8u <= high) {
            frames[depth++] = context.Rip;
            DWORD64 image = 0;
            PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image, nullptr);
            if (function == nullptr) {
                context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
                context.Rsp += 8;
            } else {
                void* handler = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, function, &context, &handler, &establisher,
                                 nullptr);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return depth;
}

constexpr std::size_t kMostSamples = 600'000u;  // a thread's: 10 minutes, 115 MB
std::thread g_sampler;
std::atomic<bool> g_stop{false};

struct Sample {
    std::int64_t qpc;
    int depth;
    Frames frames;
};

struct Target {
    HANDLE thread = nullptr;
    const char* name = "";
    std::vector<Sample> samples;
};

// One sample of `target`. The thread is suspended only while its registers and the top of its stack are copied: nothing
// that takes a lock runs then. The walk (RtlLookupFunctionEntry takes the loader's function-table lock, which a thread
// suspended while a library loads holds; an allocation takes the heap's) runs on the copy once it has resumed, its
// pointers into the stack moved into the copy.
void take(Target& target, StackCopy& copy) noexcept {
    if (target.samples.size() >= kMostSamples || SuspendThread(target.thread) == static_cast<DWORD>(-1)) return;
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    const std::int64_t qpc = galaxy::qpc_now();
    copy.size = 0u;
    DWORD64 from = 0;
    if (GetThreadContext(target.thread, &context)) {
        // The stack's committed pages from the stack pointer up (one region: NtQueryVirtualMemory, no user-mode lock).
        MEMORY_BASIC_INFORMATION region{};
        from = context.Rsp;
        if (VirtualQuery(reinterpret_cast<const void*>(from), &region, sizeof(region)) == sizeof(region) &&
            region.State == MEM_COMMIT) {
            const DWORD64 end = reinterpret_cast<DWORD64>(region.BaseAddress) + region.RegionSize;
            copy.size = static_cast<std::size_t>(std::min<DWORD64>(kStackCopyBytes, end - from));
            std::memcpy(copy.bytes.data(), reinterpret_cast<const void*>(from), copy.size);
        }
    }
    ResumeThread(target.thread);
    if (copy.size < 8u) return;
    const auto base = reinterpret_cast<DWORD64>(copy.bytes.data());
    const auto moved = [&](DWORD64 value) { return value >= from && value < from + copy.size ? value - from + base : value; };
    for (std::size_t at = 0; at + 8u <= copy.size; at += 8u) {
        DWORD64 value = 0;
        std::memcpy(&value, copy.bytes.data() + at, 8u);
        value = moved(value);
        std::memcpy(copy.bytes.data() + at, &value, 8u);
    }
    for (DWORD64* reg : {&context.Rsp, &context.Rbp, &context.Rbx, &context.Rsi, &context.Rdi, &context.R12, &context.R13,
                         &context.R14, &context.R15}) {
        *reg = moved(*reg);
    }
    Frames frames{};
    const int depth = walk(context, copy, frames);
    if (depth > 0) {
        try {
            target.samples.push_back({qpc, depth, frames});
        } catch (...) {
        }
    }
}

HANDLE open_sampled(DWORD thread_id) noexcept {
    return OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, thread_id);
}

void write(const Target& target) {
    const fs::path folder = galaxy::nebula_diagnostics_directory();
    const fs::path name =
        folder / (std::string(target.name) + "-profile-" + std::to_string(galaxy::current_process_id()) + ".txt");
    std::FILE* file = folder.empty() ? nullptr : _wfopen(name.c_str(), L"wb");
    if (file == nullptr) return;
    std::array<HMODULE, 512> modules{};
    DWORD needed = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(sizeof(modules)), &needed)) {
        for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < modules.size(); ++i) {
            MODULEINFO info{};
            char name[MAX_PATH] = {};
            if (K32GetModuleInformation(GetCurrentProcess(), modules[i], &info, sizeof(info)) &&
                K32GetModuleBaseNameA(GetCurrentProcess(), modules[i], name, MAX_PATH) != 0) {
                std::fprintf(file, "module %llx %lx %s\n", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll)),
                             static_cast<unsigned long>(info.SizeOfImage), name);
            }
        }
    }
    for (const auto& [qpc, depth, frames] : target.samples) {
        std::fprintf(file, "sample t%llx", static_cast<unsigned long long>(qpc));
        for (int i = 0; i < depth; ++i) std::fprintf(file, " %llx", static_cast<unsigned long long>(frames[i]));
        std::fputc('\n', file);
    }
    std::fclose(file);
    char text[128];
    std::snprintf(text, sizeof(text), "%zu samples in %s-profile-%lu.txt", target.samples.size(), target.name,
                  galaxy::current_process_id());
    log_line("profile:", text);
}

// The game thread from the start; each thread that adds itself (profiled_threads::add_current) from the millisecond after.
void run(HANDLE game) {
    const auto copy = std::make_unique<StackCopy>();
    std::vector<Target> targets;
    targets.reserve(1u + galaxy::profiled_threads::kMost);
    targets.push_back({game, "game", {}});
    targets.back().samples.reserve(60'000u);
    std::size_t seen = 0u;
    auto next = Clock::now();
    while (!g_stop.load(std::memory_order_relaxed)) {
        const std::size_t claimed =
            std::min(galaxy::profiled_threads::g_claimed.load(std::memory_order_relaxed), galaxy::profiled_threads::kMost);
        while (seen < claimed) {
            const galaxy::profiled_threads::Entry& entry = galaxy::profiled_threads::g_entries[seen];
            const DWORD id = entry.id.load(std::memory_order_acquire);
            if (id == 0u) break;  // claimed, not yet complete: the next round
            ++seen;
            if (const HANDLE thread = open_sampled(id); thread != nullptr) {
                targets.push_back({thread, entry.name, {}});
                targets.back().samples.reserve(60'000u);
            }
        }
        for (Target& target : targets) take(target, *copy);
        next += std::chrono::milliseconds(1);
        sleep_until_precise(next);
    }
    for (Target& target : targets) {
        write(target);
        if (target.thread != game) CloseHandle(target.thread);
    }
}

void start(DWORD thread_id) {
    const HANDLE sampled = open_sampled(thread_id);
    if (sampled == nullptr) {
        return;
    }
    g_sampler = std::thread([sampled] {
        run(sampled);
        CloseHandle(sampled);
    });
}

// At exit: the samples so far, written.
void finish() {
    if (g_sampler.joinable()) {
        g_stop.store(true, std::memory_order_relaxed);
        g_sampler.join();
    }
}

}  // namespace game_profile
#endif

// The mods' code, started once the game is attached.
std::vector<galaxy::mods::PluginFile> gPlugins;
galaxy::mods::ModRows gModRows;
bool gModsChangeGame = false;
// The mods on this session (the scan's enabled ones): the mod log is made only when there are any.
std::uint32_t gModsOn = 0;
// Those of them a player turned on: every one but the harness's own game half (is_harness_half). With none the game's
// check of placements after the start is not called (luma_refs.h).
std::uint32_t gPlayersModsOn = 0;
// The placed packages of this start, for the start's check (modlog::check_packages).
std::vector<galaxy::modlog::StartPackage> gStartPackages;

// The two folders the host reads from (the package layout):
// - the program's folder (program_directory(), executable_path()): one for both CPU levels, since Nebula.exe and
//   Nebula-x86-64-v2.exe lie side by side. Tables, dxc\, nebula-import.exe, the restart's and the
//   crash report's program come from there.
// - module_folder(): the folder of the game module actually loaded (the program's folder, its x86-64-v2 folder on a CPU
//   without x86-64-v3, or --module's folder). Everything that belongs to one build of the module is read from here,
//   never from the program's folder: each CPU folder holds its own module and the files made with it.
fs::path gModuleFolder;

[[maybe_unused]] const fs::path& module_folder() {
    return gModuleFolder;
}

// The module beside the program for this CPU: on x86-64 Windows and Linux, x86-64-v2 holds the build for a CPU without
// x86-64-v3 (native/build.ps1, platform/linux/build_linux.sh).
fs::path default_module_path(const fs::path& program_folder) {
    fs::path module = program_folder;
#if NEBULA_CPU_LEVEL_X86 && (defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__)))
    if (!cpu_runs_x86_64_v3()) {
        module /= "x86-64-v2";
        log_line("host:", "the CPU lacks x86-64-v3: the x86-64-v2 game module");
    }
#endif
#if defined(_WIN32)
    return module / "smg_game.dll";
#elif defined(__APPLE__)
    return module / "libsmg_game.dylib";
#else
    return module / "libsmg_game.so";
#endif
}

#if defined(_WIN32)
// The system's text of an error code (GetLastError), in UTF-8, without its line end.
std::string windows_error_text(DWORD code) {
    wchar_t* wide = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, code, 0, reinterpret_cast<LPWSTR>(&wide), 0, nullptr);
    std::string text;
    if (length != 0u && wide != nullptr) {
        std::wstring_view view(wide, length);
        while (!view.empty() && (view.back() == L'\r' || view.back() == L'\n' || view.back() == L' ')) view.remove_suffix(1);
        const int size = WideCharToMultiByte(CP_UTF8, 0, view.data(), static_cast<int>(view.size()), nullptr, 0, nullptr, nullptr);
        if (size > 0) {
            text.resize(static_cast<std::size_t>(size));
            WideCharToMultiByte(CP_UTF8, 0, view.data(), static_cast<int>(view.size()), text.data(), size, nullptr, nullptr);
        }
    }
    if (wide != nullptr) LocalFree(wide);
    char number[32];
    std::snprintf(number, sizeof(number), "error %lu", static_cast<unsigned long>(code));
    return text.empty() ? std::string(number) : text + " (" + number + ")";
}
#endif

// Loads the module and says why when the system will not (game_module.h load_failure). nullptr: it did not load, and
// `why` is the line to stop with.
void* open_module(const fs::path& path, std::string& why) {
#if defined(_WIN32)
    // By its \\?\ form where the path is long (windows_paths.h library_path): from a 240-character folder the plain
    // form was refused with error 206 and the game stopped at its start (RTQA-019).
    void* module = LoadLibraryW(::galaxy::windows::library_path(path.wstring()).c_str());
    const std::string system_text = module == nullptr ? windows_error_text(GetLastError()) : std::string{};
#else
    // Global: find_function (a native plugin's hook) finds the game's functions here.
    void* module = dlopen(path.string().c_str(), RTLD_NOW | RTLD_GLOBAL);
    std::string system_text;
    if (module == nullptr) {
        const char* const reason = dlerror();
        system_text = reason != nullptr ? reason : "";
    }
#endif
    if (module == nullptr) why = galaxy::game_module::load_failure(path, system_text);
    return module;
}

void load_module(const fs::path& path) {
    std::error_code absolute_error;
    const fs::path absolute = fs::absolute(path, absolute_error);
    gModuleFolder = (absolute_error ? path : absolute).parent_path();
    std::string why;
    // By its whole path: library_path gives a long one its \\?\ form only from a drive or a share.
    void* const module = open_module(absolute_error ? path : absolute, why);
    if (module == nullptr) {
        // The whole path in the log (the line the report quotes names the file and its folder's last two names).
        log_line("game module:", ("tried " + utf8_of(absolute_error ? path : absolute)).c_str());
        die("%s", why.c_str());
    }
    gModule.attach = reinterpret_cast<decltype(gModule.attach)>(find_symbol(module, "nebula_game_attach"));
    gModule.run = reinterpret_cast<decltype(gModule.run)>(find_symbol(module, "nebula_game_run"));
    gModule.module = module;
    gModule.audio_tick = reinterpret_cast<decltype(gModule.audio_tick)>(find_symbol(module, "nebula_game_sound_frame"));
    gModule.mii_valid = reinterpret_cast<decltype(gModule.mii_valid)>(find_symbol(module, "nebula_game_mii_valid"));
    gModule.mii_changed =
        reinterpret_cast<decltype(gModule.mii_changed)>(find_symbol(module, "nebula_game_mii_changed"));
}

#if defined(NEBULA_HOST_RENDERER)


#endif

// The game: Setup's game.pak, the asset store (galaxy/asset_store.h).
struct Pak {
    char id[7] = {};  // the game id
    galaxy::assets::AssetStore store;
    fs::path store_file;
};
Pak gPak;
// A part of the game a start with mods needs, found missing at the start check's first step: every mod is off
// (docs/modding/concepts/how-nebula-loads-mods.md).
std::optional<galaxy::startcheck::MissingPart> gMissingPart;

// The harness's own game half (luma-test, placed by tools/lumacore/luma_test.py in a harness run, which sets
// LUMA_HARNESS_PLAN) is the test's instrument, not a player's mod: a start that turns every mod off (a safe start, a
// missing part) leaves it on, or no such start could be run as a test (it gives the setup and the steps, and ends the run).
bool is_harness_half(const std::string& mod_id) {
    return galaxy::mods::harness_half(mod_id);
}

// A safe start asked at launch: --safe-start 1, or Shift held as Nebula starts (Windows, a visible start).
bool safe_start_asked() {
    bool asked = ::galaxy::launch_args().safe_start;
#if defined(NEBULA_HOST_RENDERER)
    asked = asked || galaxy::bench::running();  // a benchmark measures the game itself: every mod off, as a safe start
#endif
#if defined(_WIN32)
    asked = asked || (!::galaxy::launch_args().started_hidden && (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
#endif
    return asked;
}

bool open_pak(const fs::path& path) {
    gPak.store_file = path;
    if (!gPak.store.open(path)) {
#if defined(_WIN32)
        log_line("import:", "The game files need importing again. Open Nebula Setup and import the game.");
#elif defined(__linux__) && !defined(__ANDROID__)
        // nebula-launch and the AppImage's AppRun prepare a game of another form again before the game starts (N-1094).
        // Its start is what luma_test.py looks for.
        log_line("import:", "The game files need importing again: start Nebula from its menu entry or its AppImage, which prepares "
                            "them again from your disc image, or run install.sh --disc <image>.");
#else
        log_line("import:", "The game files need importing again from your disc image.");
#endif
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
        if (!::galaxy::launch_args().started_hidden) {
            MessageBoxW(nullptr, L"Open Nebula Setup and import the game again.", L"Nebula", MB_OK | MB_ICONINFORMATION);
        }
#endif
        return false;
    }
    // The releases the module plays (NebulaRegion.hpp): North America, Europe, Japan and Korea.
    std::snprintf(gPak.id, sizeof(gPak.id), "%.6s", std::string(gPak.store.game_id()).c_str());
    if (std::strcmp(gPak.id, "RMGE01") != 0 && std::strcmp(gPak.id, "RMGP01") != 0 &&
        std::strcmp(gPak.id, "RMGJ01") != 0 && std::strcmp(gPak.id, "RMGK01") != 0) {
        die("%s holds %.6s, not Super Mario Galaxy for North America, Europe, Japan or Korea", utf8_of(path.filename()).c_str(), gPak.id);
    }
    return true;
}

// The calling thread's name, as profilers, debuggers and the CPU report show it; on POSIX systems its own stack for a
// fatal signal's report (galaxy/signal_stack.h, P-017).
void name_thread(const wchar_t* name) {
    galaxy::signal_stack::enter();
#if defined(_WIN32)
    (void)galaxy::host::set_thread_stack_guarantee();  // ST4: room for its own stack overflow's report
    ::galaxy::win::set_thread_description(GetCurrentThread(), name);
#else
    char narrow[16];
    std::snprintf(narrow, sizeof(narrow), "%ls", name);
#if defined(__APPLE__)
    pthread_setname_np(narrow);
#else
    pthread_setname_np(pthread_self(), narrow);
#endif
#endif
}

// A worker thread taking jobs in order.
class Worker {
public:
    explicit Worker(const wchar_t* name) : name_(name) {}

    template <typename F>
    void post(F&& job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.emplace_back(std::forward<F>(job));
        }
        ready_.notify_one();
    }

    void start() {
        thread_ = std::thread([this] {
            name_thread(name_);
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    ready_.wait(lock, [this] { return !jobs_.empty(); });
                    job = std::move(jobs_.front());
                    jobs_.pop_front();
                }
                job();
            }
        });
        thread_.detach();
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::function<void()>> jobs_;
    std::thread thread_;
    const wchar_t* name_;
};

Worker gFs(L"Nebula Host Saves");

// The save folder's root: the game's paths under it, each checked.
fs::path gSaveRoot;

// The game's save folder under it (its four-character code). A console save an earlier version left is the
// importer's (save_transfer::left_console_save), given to the game once at the start (gLeftConsoleSave).
std::string gSaveDataPath;
// That console save's bytes, kept for the process's life: the module reads them at its first load (nebula_save_import.h).
std::vector<std::byte> gLeftConsoleSave;
// A mod's own save folder (Riivolution's savegame): the game's save files go there instead.
fs::path gModSaveRoot;

bool save_folder_path(const char* path, fs::path* out) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }
    fs::path result = !gModSaveRoot.empty() && !gSaveDataPath.empty() && std::string_view(path).starts_with(gSaveDataPath)
                          ? gModSaveRoot
                          : gSaveRoot;
    for (const fs::path& part : fs::path(path + 1)) {
        // A part with a drive or a root would replace the folder instead of joining it.
        if (part == ".." || part == "." || part.has_root_name() || part.has_root_directory()) {
            return false;
        }
        result /= part;
    }
    *out = result;
    return true;
}

// The sound clock: the game starts it with its frame's length (sound ticks a second); the lock guards the running
// flag and the rate, and the clock thread waits on the condition variable until both are set.
std::mutex gSoundClockLock;
std::condition_variable gSoundClockWake;
uint32_t gSoundTicksPerSecond = 0;
bool gSoundClockRunning = false;

#if defined(NEBULA_HOST_RENDERER)
extern galaxy::host::NativeGameAudio* gAudio;
#endif

// The app out of sight (SDL hosts: Android's background): the display and audio clocks stop, so the game waits at
// its next frame; they restart from its return, with nothing to catch up.
std::mutex gSuspendLock;
std::condition_variable gSuspendWake;
bool gSuspended = false;  // guarded by gSuspendLock

// The window lost focus and the player chose PAUSE (runtime settings, focus_loss): set when it is lost, taken by the game
// once it can open its pause menu (svc_take_pause_request), dropped when the window is in front again unless it was minimised
// (the game is held then and takes it at its first frame after the return).
std::atomic<bool> gPauseRequest{false};

#if defined(NEBULA_HOST_RENDERER)
// ON LOSING FOCUS (runtime settings focus_loss) for a desktop window, called from the main loop with whether the window is
// not in front (`away`, minimised included) and whether it is minimised now. PAUSE has the game open its pause menu (the
// pause button's path, so its timers stop), MUTE silences the sound (the mixer reads background_muted) and the game goes
// on; KEEP RUNNING does nothing. Minimising holds the game whatever is chosen.
[[maybe_unused]] void follow_focus_loss(bool away, bool minimised_now) {  // desktop windows only
    static bool was_away = false;
    static bool away_minimised = false;
    static std::chrono::steady_clock::time_point lapse{};
    const galaxy::FocusLoss focus = galaxy::get_runtime_settings().focus_loss;
    if (away && !was_away && focus == galaxy::FocusLoss::Pause) {
        gPauseRequest.store(true, std::memory_order_release);
    }
    if (away) {
        away_minimised = away_minimised || minimised_now;
    }
    if (!away && was_away) {
        if (!away_minimised) {
            gPauseRequest.store(false, std::memory_order_release);
        } else {
            // Held while minimised: the game takes the request at its first frame back; a game that cannot pause then
            // (a cutscene) lets it lapse rather than pause long after the player returned.
            lapse = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        }
        away_minimised = false;
    }
    if (focus != galaxy::FocusLoss::Pause && !away_minimised) {
        gPauseRequest.store(false, std::memory_order_release);
    }
    if (!away && lapse != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() >= lapse) {
        gPauseRequest.store(false, std::memory_order_release);
        lapse = std::chrono::steady_clock::time_point{};
    }
    if (away != was_away) {
        log_line("host:", away ? "window not in front" : "window in front");
    }
    was_away = away;
    galaxy::set_background_muted(away && focus == galaxy::FocusLoss::Mute);
#if defined(NEBULA_REAL_WIIMOTE)
    // CT1: a real Wii Remote's motor stops while the window is not in front, whatever ON LOSING FOCUS says.
    galaxy::host::real_wiimote_set_focused(!away);
#endif
}
#endif

// When the player last gave the game an input (a button, a stick pushed, the pointer moved) and when the game last played a
// movie's sound, in steady-clock milliseconds (power_policy.h): the host's main loop tells the OS whether anyone is playing.
// 0 until the first; the start counts as an input.
#if defined(NEBULA_HOST_RENDERER)
std::atomic<int64_t> gLastInputMs{0};
std::atomic<int64_t> gLastMovieMs{-1};

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
#endif

// The start runs ahead: the game shows nothing until its first 3D scene (the title's, or a test's galaxy), and its
// loads advance a step each frame while it takes well under a millisecond a frame, so until then frames come every
// kBootPeriod and one frame a display period is presented. The first 3D scene, or kBootFrames frames, end it.
constexpr auto kBootPeriod = std::chrono::microseconds(2000);
constexpr uint32_t kBootFrames = 600;
std::atomic<bool> gBootFast{true};

// The start is over at the first scene's first frame: a crash from then on is one in play (mod_crash.h), and the mods
// whose code ran at this start leave the list of those whose code crashed at their last start. Game thread.
bool gStartDone = false;

void note_start_done() {
    gStartDone = true;
    galaxy::mod_crash::set_phase(galaxy::mod_crash::Phase::kPlay);
    if (gPlugins.empty()) return;
    std::vector<std::string> ran;
    ran.reserve(gPlugins.size());
    for (const galaxy::mods::PluginFile& plugin : gPlugins) ran.push_back(plugin.mod_id);
    galaxy::mods::note_start_done(ran);
}

void end_boot_fast(const char* why) {
    if (gBootFast.exchange(false, std::memory_order_relaxed)) {
        boot_mark(why);
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::set_frame_end_presents(true);
#endif
    }
}

// An extension's fixed steps (NEBULA_EXT_FIXED_STEPS): the game's time is its frame count. The host's frame and audio
// clocks do not run; the game takes each frame when it has nothing to run (test_frame_step), disc reads complete inside
// their call, and the steady clock counts frames. Two runs of one build then match frame for frame.
bool deterministic_mode() {
    return (galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
}
std::atomic<uint64_t> gDeterministicFrames{0};

// True when it waited.
bool wait_while_suspended() {
    std::unique_lock<std::mutex> lock(gSuspendLock);
    if (!gSuspended) {
        return false;
    }
    const galaxy::NamedWait waiting("the end of the suspension");
    gSuspendWake.wait(lock, [] { return !gSuspended; });
    return true;
}

#if !defined(NEBULA_HOST_RENDERER)
// Headless, nothing is mixed: the game's sound logic runs on the clock.
void sound_clock_thread() {
    if (deterministic_mode()) {
        return;  // the audio ticks come with each frame (svc_test_frame_step)
    }
    name_thread(L"Nebula Host Audio");
    auto next = std::chrono::steady_clock::now();
    for (;;) {
        uint32_t ticks_per_second = 0;
        {
            std::unique_lock<std::mutex> lock(gSoundClockLock);
            gSoundClockWake.wait(lock, [] { return gSoundClockRunning && gSoundTicksPerSecond != 0; });
            ticks_per_second = gSoundTicksPerSecond;
        }
        gSoundBlocks.fetch_add(1, std::memory_order_relaxed);
        gModule.audio_tick();
        next += std::chrono::nanoseconds(static_cast<int64_t>(1e9 / ticks_per_second));
        std::this_thread::sleep_until(next);
    }
}
#endif

#if defined(NEBULA_HOST_RENDERER)
// The player's sound profile (runtime_settings.h audio_profile, audio_space, audio_headphones) for the mixer, which takes
// it between frames (native_audio.cpp, audio_dsp.h). The host's loop, every turn: a change in the settings applies at the
// next frame of sound.
static_assert(static_cast<int>(galaxy::SoundSpace::OpenSpace) == static_cast<int>(galaxy::audio::SpaceChoice::OpenSpace) &&
                  static_cast<int>(galaxy::SoundSpace::Cave) == static_cast<int>(galaxy::audio::SpaceChoice::Cave),
              "the settings' spaces are the mixer's, in order");
void publish_sound_profile() {
    const galaxy::RuntimeAudioSettings audio = galaxy::get_runtime_settings().audio;
    galaxy::audio::DspSettings dsp;
    dsp.profile = audio.profile == galaxy::SoundProfile::Native ? galaxy::audio::DspProfile::Native
                                                                : galaxy::audio::DspProfile::Authored;
    dsp.space = static_cast<galaxy::audio::SpaceChoice>(static_cast<std::uint8_t>(audio.space));
    dsp.headphones = audio.headphones;
    galaxy::audio::publish_dsp_settings(dsp);
}
#endif

// The device asks for the game's next frame of sound, on its thread.
void audio_frame_tick() {
    gSoundBlocks.fetch_add(1, std::memory_order_relaxed);
    gModule.audio_tick();
}

#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
// The refreshes of the display the game window is on, looked at twice a second (PW5): the window's own monitor's vblanks
// (host_window::vblank_grid, timed on that monitor's output). DwmGetCompositionTimingInfo takes no window since
// Windows 8.1 and reads the compositor's clock, the primary monitor's: on a desktop of mixed refresh rates with the game
// on another monitor, the step's phase and lock followed the wrong panel. It stands in only while the window's grid is
// not timed yet, and only for a window on the primary monitor.
std::optional<galaxy::host::DisplayRefresh> display_refresh() {
    static std::optional<galaxy::host::DisplayRefresh> known;
    static int64_t earlier_vblank_ns = 0;
    static galaxy::ClockInterval look{500, true};
    if (!look.due()) return known;
    known.reset();
    const bool variable = galaxy::render::g_variable_refresh.load(std::memory_order_relaxed);
    const HWND window = reinterpret_cast<HWND>(
        galaxy::render::host_window::pointer_hwnd.load(std::memory_order_acquire));
    std::optional<galaxy::host::DisplayRefresh> now;
    int64_t vblank_qpc = 0;
    int64_t period_qpc = 0;
    if (window != nullptr && galaxy::render::host_window::vblank_grid(window, vblank_qpc, period_qpc) && period_qpc > 0) {
        now = galaxy::host::DisplayRefresh{galaxy::qpc_to_ns(vblank_qpc), galaxy::qpc_to_ns(period_qpc), variable};
    } else {
        const POINT origin{0, 0};
        const bool primary = window == nullptr || MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) ==
                                                      MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
        DWM_TIMING_INFO timing{};
        timing.cbSize = sizeof(timing);
        if (primary && SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod != 0u) {
            now = galaxy::host::DisplayRefresh{galaxy::qpc_to_ns(static_cast<int64_t>(timing.qpcVBlank)),
                                               galaxy::qpc_to_ns(static_cast<int64_t>(timing.qpcRefreshPeriod)), variable};
        }
    }
    if (now) {
        if (earlier_vblank_ns != 0 && galaxy::host::refreshes_in_step(earlier_vblank_ns, *now)) known = now;
        earlier_vblank_ns = now->vblank_ns;
    } else {
        earlier_vblank_ns = 0;
    }
    return known;
}

// The next frame's start after the one due at `start_ns` (the runtime's clock, nanoseconds; frame_phase.h). The work is
// the step before's own (I-013): from its moment to when the render thread had its list done (present_clock.h
// StepWork, keyed by the moment set_step_moment gave it) less its waits for the display, with in-between pictures on or
// off; a step not done yet is read at a later one (StepWorkReader).
int64_t next_frame_start(int64_t start_ns, std::chrono::nanoseconds period) {
    static galaxy::host::FramePhase phase;
    static galaxy::render::StepWorkReader steps;
    static int64_t previous_ns = 0;
    // The fast boot's steps of 2 ms: no work of theirs is asked for later either.
    if (period.count() < galaxy::host::FramePhase::kLeastPlayedNs) {
        previous_ns = 0;
        galaxy::render::g_step_paced.store(false, std::memory_order_relaxed);
        return start_ns + period.count();
    }
    const int64_t work_qpc = steps.next(galaxy::render::g_step_work, previous_ns != 0 ? galaxy::qpc_from_ns(previous_ns) : 0);
    const int64_t work_ns = work_qpc > 0 ? galaxy::qpc_to_ns(work_qpc) : 0;
    previous_ns = start_ns;
    const int64_t next_ns = phase.next_start(start_ns, work_ns, period.count(), display_refresh(),
                                             galaxy::render::g_in_between_on.load(std::memory_order_relaxed),
                                             galaxy::render::g_step_clock_held.load(std::memory_order_relaxed) ||
                                                 !galaxy::render::g_start_over.load(std::memory_order_relaxed));
    galaxy::render::g_step_slewing.store(phase.slewing(), std::memory_order_relaxed);
    galaxy::render::g_step_paced.store(phase.locked(), std::memory_order_relaxed);
    // Each change that lasted a second, the first 40 of a run: what a player's log says of an uneven game.
    static galaxy::host::FramePhase::State said = galaxy::host::FramePhase::State::Starting;
    static uint32_t steps_in = 0;
    static uint32_t lines = 0;
    steps_in = phase.state() == said ? 0u : steps_in + 1u;
    if (steps_in == 60u && lines < 40u) {
        ++lines;
        steps_in = 0u;
        said = phase.state();
        static constexpr const char* kWhy[] = {"follows the display", "keeps its own time: the display's refreshes are not known",
                                               "keeps its own time: the display's rate is no multiple of 60",
                                               "keeps its own time for up to ten seconds: refreshes were missed again and again",
                                               "keeps its own time: a step takes most of a frame", "is starting"};
        char text[160];
        std::snprintf(text, sizeof(text), "the step clock %s (step %.1f ms, room %.1f ms)", kWhy[static_cast<std::size_t>(said)],
                      static_cast<double>(work_ns) / 1e6, static_cast<double>(phase.budget_ns()) / 1e6);
        log_line("[pace]", text);
    }
    return next_ns;
}

// Tells the OS about the player's presence (power_policy.h) when it changes: the process asks for efficiency (EcoQoS) while the
// window is covered, minimised, or left alone for a minute with no cutscene; the display is held on only while the window
// is in front and someone plays or watches. Called from the host's main loop, which is also the thread that holds the display.
void apply_power_wish(bool background, bool minimised) {
    static galaxy::host::PowerWish applied;  // the OS's state at the start: full speed, the display's own timers
    static const int64_t started_ms = steady_ms();  // the start counts as an input
    const int64_t now_ms = steady_ms();
    const galaxy::host::PowerFacts facts{now_ms, std::max(gLastInputMs.load(std::memory_order_relaxed), started_ms),
                                         gLastMovieMs.load(std::memory_order_relaxed), background, minimised};
    const galaxy::host::PowerWish wish = galaxy::host::power_wish(facts);
    if (wish == applied) {
        return;
    }
    if (wish.efficient != applied.efficient) {
        galaxy::host::set_process_efficiency(wish.efficient);
        log_line("[power]", wish.efficient ? "efficiency requested (away)" : "full speed (in front)");
    }
    if (wish.display_required != applied.display_required) {
        galaxy::host::keep_display_on(wish.display_required);
        log_line("[power]", wish.display_required ? "display held on (playing)" : "display left to the OS's timers");
    }
    applied = wish;
}
#endif

// The game's step: 60 a second (game_step.h), or, on a display within 0.2 % of a whole number of steps' refreshes
// (galaxy/step_lock.h; exact with in-between pictures on), that many of the display's refreshes, so no picture repeats
// against it. On Android and Apple the step waits for the display's own vsync by the same rule (every second one at
// 120 Hz); the host's clock takes over where the display gives none. A late wake-up keeps the steps' due moments: the
// steps it missed run back to back, so the game's time keeps to the wall clock's (P-274); a clock further behind than
// FrameDue::kCatchUpNs (a load, a stall) drops those steps with one log line and starts again from now.
void svc_frame_wait(void*) {
#if defined(NEBULA_HOST_RENDERER)
    galaxy::pacing::step_done();  // the game thread is back: the step's own work ends here
#endif
    const HostWait waiting("the frame wait");
    const auto display_period = std::chrono::nanoseconds(galaxy::kGameStepNs);
    static auto period = gBootFast.load(std::memory_order_relaxed) ? std::chrono::nanoseconds(kBootPeriod) : display_period;
    // The due moments are on the runtime's clock (frame_due.h): never a steady_clock value, which on a Mac that has slept
    // is hours ahead of it.
    static galaxy::FrameDue frame_due;
    static uint32_t cut_logged = 0;
    const auto clock_ns = [] { return galaxy::qpc_to_ns(galaxy::qpc_now()); };
#if defined(NEBULA_HOST_SDL)
    static int64_t vsync_ns = 0;
    static uint32_t on_vsync = 0;
    static uint32_t frames = 0;
    static uint64_t steps = 0;  // since the start: a longest frame's number in the pacing line
    static auto window_began = Clock::now();
    // Each frame thread's CPU time over the window: its sum, its longest frame and that frame's number.
    struct ThreadWindow {
        const char* name = nullptr;
        int64_t sum = 0;
        int64_t longest = 0;
        uint64_t longest_step = 0;
    };
    static constexpr std::size_t kThreads = 4;
    static ThreadWindow threads[kThreads];
#endif
    for (;;) {
        // The step's work ends here: the wait for the next is not work to the performance hints.
        galaxy::host::perf_hint_busy(false);
        // G10.13: the step clock is held (FrameDue::catch_up_limit) while a closed wipe covers the screen, a scene loads, or
        // a load's end is not yet shown (present_clock.h g_load_end_pending; 2 s of steps at most). Read before the wait, for
        // the display clock's slot, and after it, for the host clock's.
#if defined(NEBULA_HOST_RENDERER)
        static std::uint32_t load_end_steps = 0u;
        constexpr std::uint32_t kLoadEndMostSteps = 120u;
        if (galaxy::render::g_scene_loading.load(std::memory_order_relaxed) == 1) {
            galaxy::render::g_load_end_pending.store(1, std::memory_order_relaxed);
            load_end_steps = 0u;
        } else if (galaxy::render::g_load_end_pending.load(std::memory_order_relaxed) == 1 &&
                   ++load_end_steps > kLoadEndMostSteps) {
            galaxy::render::g_load_end_pending.store(0, std::memory_order_relaxed);
        }
        const bool covered = galaxy::render::lead_covered() == 1 ||
                             galaxy::render::g_load_end_pending.load(std::memory_order_relaxed) == 1;
        galaxy::render::g_step_clock_held.store(covered, std::memory_order_relaxed);
#else
        const bool covered = false;
#endif
        // The step's moment on the runtime's clock: the display's vsync it waited for, else the host clock's due time,
        // reached by a precise wait (precise_wait.h: a timer woken late would start the step late).
        std::int64_t due_qpc = 0;
        // A moment too far ahead is a fault of a clock, never a wait: one line says it and the wait is one period.
        const galaxy::FrameDue::Due kept = frame_due.due(clock_ns(), period.count());
        if (kept.cut && cut_logged++ < 5u) {
            char text[160];
            std::snprintf(text, sizeof(text), "the next frame was due %lld ms ahead (at most %lld ms): the wait is cut to one period",
                          static_cast<long long>(kept.ahead_ns / 1000000), static_cast<long long>(galaxy::FrameDue::kMostNs / 1000000));
            log_line("host:", text);
        }
#if defined(NEBULA_HOST_SDL)
        // The step clock's wait in the timeline, as on Windows (P-334: the measures take a step's work from its end to the
        // next wait's start). a: the step's due time on the host's clock; the display's vsync is known only when the wait returns.
#if defined(NEBULA_HOST_RENDERER)
        galaxy::timeline::record(galaxy::timeline::Event::StepWaitBegin, static_cast<std::uint64_t>(galaxy::qpc_from_ns(kept.ns)), 0u);
#endif
        const bool in_between_now = galaxy::render::g_in_between_on.load(std::memory_order_relaxed);
        const bool vsync = galaxy::sdl::wait_display_frame(period.count(), vsync_ns, in_between_now);
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::g_step_paced.store(vsync, std::memory_order_relaxed);
#endif
        if (vsync) {
            due_qpc = vsync_ns;
            // A2.4: the step starts as late in its slot as its work and the compositor's latch allow (SlotPhase), as
            // Windows' FramePhase starts it: the input it reads is that much fresher, its picture shown at the same
            // refresh. The step's moment stays the slot. The last step's work runs from its slot to its list done less
            // the hold it was given.
            static galaxy::math::SlotPhase slot_phase;
            static std::int64_t held_slot_ns = 0;
            static std::int64_t held_ns = 0;
            std::int64_t refresh_ns = 0;
            std::int64_t latest_vsync_ns = 0;
            const bool refresh_known = galaxy::sdl::vsync_grid(latest_vsync_ns, refresh_ns);
#if defined(NEBULA_HOST_RENDERER)
            const std::int64_t since_slot = held_slot_ns != 0 ? galaxy::render::g_step_work.work(held_slot_ns) : 0;
#else
            const std::int64_t since_slot = 0;
#endif
            const std::int64_t last_work = since_slot > held_ns ? since_slot - held_ns : 0;
            const std::int64_t lead = refresh_known ? galaxy::math::SlotPhase::least_lead(
                                                          period.count(), galaxy::render::PresentSlots::kLeastDepthNs, refresh_ns)
                                                    : 0;
            held_ns = slot_phase.hold(last_work, lead, period.count(), in_between_now);
            held_slot_ns = vsync_ns;
            if (held_ns > 0) galaxy::PreciseWait::for_this_thread().until(vsync_ns + held_ns);
        } else {
            due_qpc = galaxy::qpc_from_ns(kept.ns);
            galaxy::PreciseWait::for_this_thread().until(due_qpc);
            // The display clock's next slot follows this step, not the last vsync before the grid lapsed (vsync_grid.h).
            vsync_ns = galaxy::display_clock_last(false, vsync_ns, kept.ns);
        }
#if defined(NEBULA_HOST_RENDERER)
        galaxy::timeline::record(galaxy::timeline::Event::StepWaitEnd, 0u, 0u);
#endif
#else
        due_qpc = galaxy::qpc_from_ns(kept.ns);
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER)
        galaxy::timeline::record(galaxy::timeline::Event::StepWaitBegin, static_cast<std::uint64_t>(due_qpc), 0u);
#endif
        galaxy::PreciseWait::for_this_thread().until(due_qpc);
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER)
        galaxy::timeline::record(galaxy::timeline::Event::StepWaitEnd, 0u, 0u);
#endif
#endif
        if (wait_while_suspended()) {
            frame_due.set_next(clock_ns() + period.count());
            continue;
        }
        // The last step's work (the game and render threads' busy wall time), to the performance hints (Android).
        [[maybe_unused]] const int64_t work = galaxy::host::perf_hint_frame_done();
        if (period != display_period && !gBootFast.load(std::memory_order_relaxed)) {
            period = display_period;
        }
        // The hints' budget is the frame the clock keeps now (the short boot frame, then the game step).
        galaxy::host::perf_hint_set_target(period.count());
        const std::int64_t now_ns = clock_ns();
        // While the step clock is held (above), a step's lateness is dropped, not run back to back (G10.13).
        const std::int64_t catch_up_ns = galaxy::FrameDue::catch_up_limit(covered, period.count());
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
        frame_due.set_next(next_frame_start(frame_due.next(), period));
        std::int64_t dropped_ns = frame_due.catch_up(now_ns, period.count(), catch_up_ns);
#else
        std::int64_t dropped_ns = frame_due.waited(now_ns, period.count(), catch_up_ns);
#endif
        [[maybe_unused]] const auto now = Clock::now();  // a length of time only (the pacing line's window)
#if defined(NEBULA_HOST_SDL)
        if (vsync) {
            frame_due.set_next(now_ns + period.count());  // the host's clock continues from the display's
            dropped_ns = 0;  // the vsync grid keeps its own slots and says what it drops (wait_display_frame)
            ++on_vsync;
        }
        // Every 10 s: how the frames were paced (the window's wall time, how many began on the display's vsync) and
        // each frame thread's CPU time (average, and the longest with its frame's number), so a slow frame is the game
        // step's or the render thread's.
        galaxy::host::ThreadWork work_now[kThreads];
        const std::size_t thread_count = galaxy::host::perf_hint_last_work(work_now, kThreads);
        ++steps;
        for (std::size_t i = 0; i < thread_count; ++i) {
            ThreadWindow& t = threads[i];
            t.name = work_now[i].name;
            if (work_now[i].cpu_ns < 0) continue;
            t.sum += work_now[i].cpu_ns;
            if (work_now[i].cpu_ns > t.longest) {
                t.longest = work_now[i].cpu_ns;
                t.longest_step = steps;
            }
        }
        ++frames;
        if (now - window_began >= std::chrono::seconds(10)) {
            const double wall_ms = std::chrono::duration<double, std::milli>(now - window_began).count();
            galaxy::whole_lines::Line line;
            line.add("[pacing] %u frames in %.1f ms (%.3f ms a frame), %u on the display's vsync (%.1f Hz)", frames,
                     wall_ms, wall_ms / frames, on_vsync, galaxy::sdl::display_refresh_hz());
            for (std::size_t i = 0; i < thread_count; ++i) {
                ThreadWindow& t = threads[i];
                line.add("; %s CPU %.2f ms average, %.2f ms longest (frame %llu)", t.name != nullptr ? t.name : "thread",
                         static_cast<double>(t.sum) / frames / 1e6, static_cast<double>(t.longest) / 1e6,
                         static_cast<unsigned long long>(t.longest_step));
                t = ThreadWindow{};
            }
            line.write(stderr);
            frames = on_vsync = 0u;
            window_began = now;
        }
#endif
        if (dropped_ns > 0 && (!covered || dropped_ns > galaxy::FrameDue::kCatchUpNs)) {
            char text[160];
            std::snprintf(text, sizeof(text),
                          "the steps were %lld ms behind their due moments (at most %lld ms are run back to back): they "
                          "are dropped",
                          static_cast<long long>(dropped_ns / 1000000),
                          static_cast<long long>(galaxy::FrameDue::kCatchUpNs / 1000000));
            log_line("host:", text);
        }
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::set_step_moment(due_qpc);
        galaxy::pacing::step(due_qpc);
#else
        (void)due_qpc;
#endif
        return;
    }
}

void reads_due(uint64_t now);

// Deterministic mode's frame: the game has nothing to run. The audio ticks of one frame's length (the audio clock's
// period, without the device's correction) and the clock.
void svc_test_frame_step(void*) {
    static double due_ns = 0.0;
    uint32_t ticks_per_second = 0;
    {
        std::lock_guard<std::mutex> lock(gSoundClockLock);
        ticks_per_second = gSoundClockRunning ? gSoundTicksPerSecond : 0u;
    }
    if (ticks_per_second != 0u) {
        due_ns += 1e9 / galaxy::kGameStepRate;
        const double period_ns = 1e9 / ticks_per_second;
        while (due_ns >= period_ns) {
            due_ns -= period_ns;
            gSoundBlocks.fetch_add(1, std::memory_order_relaxed);
            gModule.audio_tick();
        }
    } else {
        due_ns = 0.0;
    }
    reads_due(gDeterministicFrames.fetch_add(1, std::memory_order_relaxed) + 1u);
}

void svc_log(void*, const char* text) {
    log_line("game:", text);
}

#if defined(_WIN32)
// --diagnostics thread-cpu: each thread's CPU time and context switches over the last second, by name (or,
// unnamed, the module and offset it started at), busiest first; threads under 0.5 ms/s are counted in the total only.
// The report's own cost (a snapshot of every thread in the system) is left out of the reporting thread's figure.
void report_thread_cpu(double tsc_hz) {
    static std::unordered_map<DWORD, uint64_t> last;
    static std::unordered_map<DWORD, uint32_t> last_switches;
    static uint64_t report_cycles = 0;
    ULONG64 report_start = 0;
    QueryThreadCycleTime(GetCurrentThread(), &report_start);
    // The process's threads and their context switches: NtQuerySystemInformation(SystemProcessInformation). On x64
    // each process record is 0x100 bytes followed by 0x50-byte thread records (thread id at +0x30, switches at +0x40).
    using SystemQueryFn = LONG(WINAPI*)(int, void*, ULONG, ULONG*);
    static const auto system_query = reinterpret_cast<SystemQueryFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    static std::vector<uint8_t> buffer(4u << 20);
    struct ThreadSample {
        DWORD id;
        uint32_t switches;
    };
    std::vector<ThreadSample> threads;
    ULONG needed = 0;
    LONG status = system_query != nullptr ? system_query(5, buffer.data(), (ULONG)buffer.size(), &needed) : -1;
    if (status == static_cast<LONG>((3u << 30) | 4u) /* STATUS_INFO_LENGTH_MISMATCH */ && needed != 0) {
        buffer.resize(needed + (1u << 20));
        status = system_query(5, buffer.data(), (ULONG)buffer.size(), &needed);
    }
    if (status != 0) {
        return;
    }
    const DWORD pid = GetCurrentProcessId();
    for (size_t offset = 0;;) {
        const uint8_t* process = buffer.data() + offset;
        uint32_t next = 0, count = 0;
        uintptr_t process_id = 0;
        std::memcpy(&next, process, 4);
        std::memcpy(&count, process + 4, 4);
        std::memcpy(&process_id, process + 0x50, sizeof(process_id));
        if (process_id == pid) {
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t* thread = process + 0x100 + i * 0x50;
                uintptr_t thread_id = 0;
                uint32_t switches = 0;
                std::memcpy(&thread_id, thread + 0x30, sizeof(thread_id));
                std::memcpy(&switches, thread + 0x40, 4);
                threads.push_back({(DWORD)thread_id, switches});
            }
            break;
        }
        if (next == 0) {
            break;
        }
        offset += next;
    }
    using QueryFn = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static const auto query = reinterpret_cast<QueryFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    struct Row {
        double ms;
        std::string name;
        uint32_t switches;
    };
    std::vector<Row> rows;
    double total = 0.0;
    const DWORD self = GetCurrentThreadId();
    for (const ThreadSample& sample : threads) {
        const DWORD thread_id = sample.id;
        const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, thread_id);
        if (thread == nullptr) {
            continue;
        }
        ULONG64 cycles = 0;
        QueryThreadCycleTime(thread, &cycles);
        if (thread_id == self) {
            cycles = report_start - report_cycles;
        }
        std::string name;
        PWSTR description = nullptr;
        if (SUCCEEDED(::galaxy::win::get_thread_description(thread, &description)) && description != nullptr && description[0] != 0) {
            // A description longer than the buffer converts to nothing: the thread then shows by its start address.
            char narrow[64] = {};
            if (WideCharToMultiByte(CP_UTF8, 0, description, -1, narrow, sizeof(narrow), nullptr, nullptr) > 0) {
                name = narrow;
            }
        }
        LocalFree(description);
        void* start = nullptr;
        HMODULE owner = nullptr;
        if (name.empty()) {
            // ThreadQuerySetWin32StartAddress (9).
            char where[160] = "?";
            if (query != nullptr && query(thread, 9, &start, sizeof(start), nullptr) == 0 &&
                GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   static_cast<LPCWSTR>(start), &owner)) {
                // The module's file name as UTF-8: an ANSI name (GetModuleFileNameA) loses what the code page lacks.
                wchar_t wide[MAX_PATH];
                const DWORD length = GetModuleFileNameW(owner, wide, MAX_PATH);
                const wchar_t* slash = length != 0 && length < MAX_PATH ? std::wcsrchr(wide, L'\\') : nullptr;
                char file[MAX_PATH * 3] = "?";
                if (slash != nullptr &&
                    WideCharToMultiByte(CP_UTF8, 0, slash + 1, -1, file, static_cast<int>(sizeof(file)), nullptr, nullptr) == 0) {
                    std::strcpy(file, "?");
                }
                std::snprintf(where, sizeof(where), "%s+0x%llx", file,
                              (unsigned long long)(static_cast<char*>(start) - reinterpret_cast<char*>(owner)));
            }
            name = "tid " + std::to_string(thread_id) + " " + where;
        }
        CloseHandle(thread);
        uint64_t& before = last[thread_id];
        const double ms = (double)(cycles - before) * 1000.0 / tsc_hz;
        before = cycles;
        total += ms;
        uint32_t& switches_before = last_switches[thread_id];
        const uint32_t switches = sample.switches - switches_before;
        switches_before = sample.switches;
        if (ms >= 0.5) {
            rows.push_back({ms, std::move(name), switches});
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ms > b.ms; });
    std::string line = "total " + std::to_string((int)(total + 0.5)) + " ms/s";
    for (const Row& row : rows) {
        char item[160];
        std::snprintf(item, sizeof(item), "; %s %.1f (%u sw)", row.name.c_str(), row.ms, row.switches);
        line += item;
    }
    log_line("cpu:", line.c_str());
    ULONG64 report_end = 0;
    QueryThreadCycleTime(GetCurrentThread(), &report_end);
    report_cycles += report_end - report_start;
}
#endif

// The stage the game reports (svc_game_stage): the game thread's own copy, and the one any thread reads with no lock
// and no heap, the crash handler's (ST12).
std::string gSceneStage;  // the game thread's only
galaxy::crash::SharedText gCrashStage;

#if defined(_WIN32)
// The lines the failing thread has to say, kept in a fixed buffer for the crash writer to log (log_line takes the heap,
// whose lock the failing thread may hold). Written only by the thread that won gCrashing, before it hands over.
char gCrashNotes[4096];
std::size_t gCrashNotesUsed = 0;
std::atomic<bool> gCrashNotesLogged{false};
// A second fault while the first is written: its code and thread, said by the writer.
std::atomic<DWORD> gCrashSecondCode{0};
std::atomic<DWORD> gCrashSecondThread{0};

void crash_note(const char* tag, const char* text) noexcept {
    for (const char* part : {tag, " ", text}) {
        for (; *part != '\0' && gCrashNotesUsed + 2u < sizeof(gCrashNotes); ++part) gCrashNotes[gCrashNotesUsed++] = *part;
    }
    gCrashNotes[gCrashNotesUsed++] = '\n';
    gCrashNotes[gCrashNotesUsed] = '\0';
}

// The noted lines, logged once, on the writer's thread (or, with no writer, the failing thread's own as a last resort).
void log_crash_notes() {
    if (gCrashNotesLogged.exchange(true)) return;
    if (const DWORD second = gCrashSecondThread.load(std::memory_order_acquire); second != 0u) {
        char text[96];
        std::snprintf(text, sizeof(text), "another fault 0x%08lX (thread %lu) waits for the dump",
                      gCrashSecondCode.load(std::memory_order_relaxed), second);
        log_line("crash:", text);
    }
    char line[sizeof(gCrashNotes)];
    std::size_t start = 0;
    for (std::size_t i = 0; i < gCrashNotesUsed; ++i) {
        if (gCrashNotes[i] != '\n') continue;
        const std::size_t length = i - start;
        std::memcpy(line, gCrashNotes + start, length);
        line[length] = '\0';
        // "crash: stage <name>", "crash: guard: <text>" and "crash: <text>": the tag ends at the space after its last colon.
        char* space = std::strchr(line, ' ');
        if (space != nullptr && std::strncmp(line, "crash: stage ", 13u) == 0) space = line + 12;
        if (space != nullptr && std::strncmp(line, "crash: guard: ", 14u) == 0) space = line + 13;
        if (space != nullptr) {
            *space = '\0';
            log_line(line, space + 1);
        }
        start = i + 1u;
    }
}

// Who the dumps are for (galaxy::crash::DumpPolicy), set when the reporter starts.
galaxy::crash::DumpPolicy gDumpPolicy;
// MINIDUMP_TYPE bits every dump has: the threads, their stacks and what they point at; a region that cannot be read
// is left out, not the end of the dump (without it a wide dump stopped at ERROR_PARTIAL_COPY with no module list,
// p0479 kit-replay).
constexpr unsigned kBaseDump = MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpIgnoreInaccessibleMemory;
unsigned dump_type_for(bool foreign) {
    return galaxy::crash::dump_type(kBaseDump, MiniDumpWithPrivateReadWriteMemory | MiniDumpWithHandleData, MiniDumpFilterModulePaths,
                                    foreign, gDumpPolicy);
}

// Crash reports. A fatal exception in the game module or the host, or the game's own fatal call, writes a minidump and
// the report (report_crash_facts) to the crash folder from a thread kept for it (the failing thread's stack may be what
// failed), logs where it happened and the game's threads, and ends the process.

HANDLE gCrashRequest;
HANDLE gCrashDone;
EXCEPTION_POINTERS* gCrashInfo;
DWORD gCrashThread;
std::atomic<int> gCrashing{0};
std::atomic<DWORD> gCrashWriterThread{0};
// The fault is outside the host and the game module (a graphics driver, a system library, a jump to no code): its
// dump keeps the process's private memory too, the heaps where that code's objects live (driver-pso-crash.md: a
// driver object's table read 0xFF, which stacks alone cannot explain). Set before gCrashRequest.
bool gCrashForeign = false;
constexpr DWORD kHeapCorruption = 0xC0000374u;  // STATUS_HEAP_CORRUPTION (ntstatus.h, which windows.h leaves out)

// After the dump: the report beside it, the progress written, the crashed thread let go, and the process ended.
[[noreturn]] void finish_crash_report(const wchar_t* dump) {
    report_crash_facts(dump);
#if defined(NEBULA_HOST_RENDERER)
    flush_progress_bounded(1500u);
#endif
    SetEvent(gCrashDone);
    // The dump and report are written: whatever the crashed thread still does (a flush behind a lock another thread
    // held when it stopped) never keeps the process alive.
    Sleep(5000);
    galaxy::whole_lines::flush(1000u);
    TerminateProcess(GetCurrentProcess(), 4);
    std::_Exit(4);
}

void crash_writer() {
    galaxy::host::name_current_thread(L"Nebula Crash Writer");
    gCrashWriterThread.store(GetCurrentThreadId());
    for (;;) {
        WaitForSingleObject(gCrashRequest, INFINITE);
        // Stacks and what they point at (the module's data segments would add its half-gigabyte image window); for a
        // fault outside our code, the private memory and the handles as well where the policy allows (dump_type_for).
        const unsigned dump_type = dump_type_for(gCrashForeign);
        // The watcher writes the dump from outside (crash_watch.h), asked with no heap and no lock of this process. The
        // dump first: what follows may meet a lock the failing thread holds.
        static wchar_t watched[galaxy::crash::kCrashPathChars];
        DWORD watch_error = 0;
        DWORD watch_snapshot = 0;
        const galaxy::crash_watch::Result watch = galaxy::crash_watch::write_dump(
            gCrashThread, gCrashInfo, dump_type, watched, std::size(watched), &watch_error, &watch_snapshot, 30000u);
        log_crash_notes();
        char text[galaxy::crash::kCrashPathChars * 3u + 64u];
        static char name[galaxy::crash::kCrashPathChars * 3u];
        if (watch != galaxy::crash_watch::Result::kNoWatcher) {
            (void)galaxy::crash::utf8_of_wide(file_name_of(watched), name, sizeof(name));
            if (watch == galaxy::crash_watch::Result::kWritten) {
                std::snprintf(text, sizeof(text), "minidump %s", name);
            } else {
                std::snprintf(text, sizeof(text), "minidump failed (0x%08lX): %s", watch_error, name);
            }
            log_line("crash:", text);
            // How it was read: a snapshot (the process held still), or the live process and why no snapshot.
            if (watch_snapshot == 0) {
                std::snprintf(text, sizeof(text), "the dump read a snapshot of the process");
            } else {
                std::snprintf(text, sizeof(text), "the dump read the live process: no snapshot (0x%08lX)", watch_snapshot);
            }
            log_line("crash:", text);
            finish_crash_report(watch == galaxy::crash_watch::Result::kWritten ? watched : nullptr);
        }
        // No watcher (it could not start, or ended): written here, from a snapshot of this process (write_own_dump).
        // The path in fixed buffers: the folder, then the kind, the time to the millisecond, the process and a count.
        static wchar_t path[galaxy::crash::kCrashPathChars];
        const wchar_t* folder = crash_folder_fixed();
        make_folders(folder);
        SYSTEMTIME now;
        GetLocalTime(&now);
        const galaxy::crash::DumpStamp stamp{now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds};
        wchar_t dump_name[96];
        std::size_t at = 0;
        if (folder[0] == L'\0' ||
            !galaxy::crash::dump_file_name(dump_name, std::size(dump_name), L"nebula-native", stamp, GetCurrentProcessId(),
                                           static_cast<unsigned>(InterlockedIncrement(&gCrashFiles)), L".dmp") ||
            !galaxy::crash::append_whole(path, std::size(path), &at, folder) ||
            !galaxy::crash::append_whole(path, std::size(path), &at, L"\\") ||
            !galaxy::crash::append_whole(path, std::size(path), &at, dump_name)) {
            log_line("crash:", "no minidump: the crash folder's path is longer than the dump's room");
            finish_crash_report(nullptr);
        }
        DWORD own_error = 0;
        const bool ok = galaxy::crash_watch::write_own_dump(gCrashThread, gCrashInfo, dump_type, path, &own_error) ==
                        galaxy::crash_watch::Result::kWritten;
        (void)galaxy::crash::utf8_of_wide(dump_name, name, sizeof(name));
        if (ok) {
            std::snprintf(text, sizeof(text), "minidump %s", name);
        } else {
            std::snprintf(text, sizeof(text), "minidump failed (0x%08lX), and no crash watcher ran: %s", own_error, name);
        }
        log_line("crash:", text);
        finish_crash_report(ok ? path : nullptr);
    }
}

void report_crash(EXCEPTION_POINTERS* info) {
    if (gCrashRequest == nullptr) {
        log_crash_notes();  // no writer thread: said here, the last resort
        return;
    }
    gCrashInfo = info;
    gCrashThread = GetCurrentThreadId();
    SetEvent(gCrashRequest);
    WaitForSingleObject(gCrashDone, 60000);
    galaxy::whole_lines::flush();
}

#if defined(_M_ARM64)
DWORD64& place_of(CONTEXT& context) { return context.Pc; }
#else
DWORD64& place_of(CONTEXT& context) { return context.Rip; }
#endif

// `context` one frame up, in its caller. The stack may be broken: read under the caller's __try.
void unwind_frame(CONTEXT& context) {
    DWORD64& pc = place_of(context);
    DWORD64 image = 0;
    const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(pc, &image, nullptr);
    if (function == nullptr) {
        // A leaf function: its return address is where the stack (or the link register) holds it.
#if defined(_M_ARM64)
        pc = context.Lr;
#else
        pc = *reinterpret_cast<const DWORD64*>(context.Rsp);
        context.Rsp += 8;
#endif
    } else {
        void* handler_data = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, pc, function, &context, &handler_data, &establisher, nullptr);
    }
}

// The mod whose plugin's code was running at a fault: the fault's own place, else the nearest plugin frame the stack
// unwinds to from it (the game's code a plugin's call reached). Null: none, or the stack can't be read.
__declspec(noinline) const char* plugin_in_fault(const EXCEPTION_POINTERS* info, bool* in_plugin) noexcept {
    if (const char* mod = galaxy::mods::plugin_at(info->ExceptionRecord->ExceptionAddress)) {
        *in_plugin = true;
        return mod;
    }
    *in_plugin = false;
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        return nullptr;
    }
    const char* found = nullptr;
    __try {
        CONTEXT context = *info->ContextRecord;
        const DWORD64& pc = place_of(context);
        for (int frame = 0; frame < 64 && pc != 0 && found == nullptr; ++frame) {
            unwind_frame(context);
            found = galaxy::mods::plugin_at(reinterpret_cast<const void*>(pc));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        found = nullptr;
    }
    return found;
}

// The crash's mod, when a plugin's code was running (gCrashFacts after gather_crash_facts).
void note_crash_plugin(const EXCEPTION_POINTERS* info) noexcept {
    // A fault the guard saw in a mod's code and did not resume: its sentence, and the mod is the guard's.
    if (const char* guard = galaxy::luma_guard::note_text(info->ExceptionRecord->ExceptionAddress)) {
        crash_note("crash: guard:", guard);
        std::snprintf(gCrashPlugin, sizeof(gCrashPlugin), "%s", galaxy::luma_guard::note_mod());
        gCrashFacts.plugin_mod = gCrashPlugin;
        gCrashFacts.in_plugin = true;
        galaxy::mod_crash::write(gCrashPlugin);
        return;
    }
    bool in_plugin = false;
    if (const char* mod = plugin_in_fault(info, &in_plugin)) {
        std::snprintf(gCrashPlugin, sizeof(gCrashPlugin), "%s", mod);
        gCrashFacts.plugin_mod = gCrashPlugin;
        gCrashFacts.in_plugin = in_plugin;
        galaxy::mod_crash::write(gCrashPlugin);
        char line[192];
        std::snprintf(line, sizeof(line), in_plugin ? "in the code of the mod %s" : "in a call the code of the mod %s made", gCrashPlugin);
        crash_note("crash:", line);
    }
}

// Another program's module or the graphics driver's, when the fault is laid to one (galaxy::crash::fault_owner): the failing
// instruction's, or the first caller's outside Windows' own files. A place in no module ends the search, and so does the
// stack's end; the report then says what it said before.
__declspec(noinline) void note_foreign_module(const EXCEPTION_POINTERS* info) noexcept {
    static wchar_t file[galaxy::crash::kCrashPathChars];  // one fault is written at a time (gCrashing)
    const galaxy::crash::ModuleFolders folders{gNebulaFolder, gDataFolder, gWindowsFolder};
    const bool whole_stack = info->ExceptionRecord->ExceptionCode != EXCEPTION_STACK_OVERFLOW;
    DWORD64 pc = reinterpret_cast<DWORD64>(info->ExceptionRecord->ExceptionAddress);
    void* base = nullptr;
    galaxy::crash::ModuleOwner owner = galaxy::crash::ModuleOwner::Windows;
    __try {
        CONTEXT context = *info->ContextRecord;
        int frame = 0;
        owner = galaxy::crash::fault_owner([&](galaxy::crash::ModuleOwner& of) {
            if (frame != 0) {
                if (!whole_stack || frame >= 64) return false;
                unwind_frame(context);
                pc = place_of(context);
            }
            ++frame;
            if (pc == 0 || RtlPcToFileHeader(reinterpret_cast<void*>(pc), &base) == nullptr) return false;
            const DWORD length = GetModuleFileNameW(static_cast<HMODULE>(base), file, static_cast<DWORD>(std::size(file)));
            if (length == 0 || length >= std::size(file)) return false;
            of = base == GetModuleHandleW(nullptr) || base == static_cast<void*>(gModule.module) ||
                         galaxy::mods::plugin_at(reinterpret_cast<const void*>(pc)) != nullptr
                     ? galaxy::crash::ModuleOwner::Nebula
                     : galaxy::crash::module_owner(file, folders);
            return true;
        });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (owner != galaxy::crash::ModuleOwner::Other) {
        return;
    }
    static char name[galaxy::crash::kCrashPathChars - 32u];
    (void)galaxy::crash::utf8_of_wide(file_name_of(file), name, sizeof(name));
    std::snprintf(gCrashForeignModule, sizeof(gCrashForeignModule), "%s+0x%llx", name,
                  static_cast<unsigned long long>(pc - reinterpret_cast<DWORD64>(base)));
    gCrashFacts.foreign_module = gCrashForeignModule;
    static char line[sizeof(gCrashForeignModule) + 64u];
    std::snprintf(line, sizeof(line), "in another program's code or the graphics driver's: %s", gCrashForeignModule);
    crash_note("crash:", line);
}

// The report, out of line: the filter below runs for every exception in the process and keeps its frame small.
[[noreturn]] __declspec(noinline) void report_fatal_exception(EXCEPTION_POINTERS* info, HMODULE owner) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    const void* address = info->ExceptionRecord->ExceptionAddress;
    // Fixed buffers only from here to the hand-over: this thread may hold the heap's lock (ST3).
    wchar_t name[MAX_PATH] = L"?";
    if (owner != nullptr) GetModuleFileNameW(owner, name, MAX_PATH);
    char text[MAX_PATH + 160];
    std::snprintf(text, sizeof(text), "exception 0x%08lX at %ls+0x%llx (thread %lu), address 0x%llx", code, file_name_of(name),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(owner)),
                  GetCurrentThreadId(),
                  static_cast<unsigned long long>(info->ExceptionRecord->NumberParameters >= 2
                                                      ? info->ExceptionRecord->ExceptionInformation[1]
                                                      : 0));
    crash_note("crash:", text);
    char stage[galaxy::crash::SharedText::kSize];
    (void)gCrashStage.read(stage, sizeof(stage));  // empty when the game thread stopped mid-write
    crash_note("crash: stage", stage);
    gather_crash_facts(galaxy::crash::Facts::Kind::Fault, text, owner == static_cast<HMODULE>(gModule.module),
                       code == EXCEPTION_STACK_OVERFLOW);
    gCrashFacts.game_data_unreadable = code == EXCEPTION_IN_PAGE_ERROR && info->ExceptionRecord->NumberParameters >= 2 &&
                                       galaxy::assets::in_store_view(info->ExceptionRecord->ExceptionInformation[1]);
    note_crash_plugin(info);
    report_crash(info);
    galaxy::whole_lines::flush(1000u);
    TerminateProcess(GetCurrentProcess(), 4);
    std::_Exit(4);
}

// Set while describe_cpp_exception reads a record: a fault there belongs to its own __except, which the vectored
// handler would otherwise see first and report as the crash.
thread_local bool tDescribingException = false;

// A C++ exception's record (MSVC's 0xE06D7363: the object, its ThrowInfo, the image base its offsets start from):
// the thrown type and, for a std::exception, what(). A rethrow (`throw;`) has neither object nor ThrowInfo. Read
// under SEH: the record comes from a failing process.
void describe_cpp_exception(const EXCEPTION_RECORD* record, char* out, std::size_t size) {
    std::snprintf(out, size, "uncaught C++ exception");
    if (record->NumberParameters < 4u) {
        return;
    }
    if (record->ExceptionInformation[1] == 0u || record->ExceptionInformation[2] == 0u) {
        std::snprintf(out, size, "uncaught C++ exception (rethrown)");
        return;
    }
    tDescribingException = true;
    __try {
        const auto base = static_cast<uintptr_t>(record->ExceptionInformation[3]);
        const auto* object = reinterpret_cast<const char*>(record->ExceptionInformation[1]);
        // ThrowInfo: attributes, unwind, forward compat, catchable types (32-bit offsets from the image base).
        const auto* throw_info = reinterpret_cast<const int32_t*>(record->ExceptionInformation[2]);
        const auto* types = reinterpret_cast<const int32_t*>(base + static_cast<uint32_t>(throw_info[3]));
        const char* thrown = nullptr;
        const char* what = nullptr;
        for (int32_t i = 0; i < types[0] && i < 16; ++i) {
            // CatchableType: properties, type descriptor, this displacement (mdisp, pdisp, vdisp), size, copy.
            const auto* type = reinterpret_cast<const int32_t*>(base + static_cast<uint32_t>(types[1 + i]));
            const char* name = reinterpret_cast<const char*>(base + static_cast<uint32_t>(type[1])) + 16;
            if (thrown == nullptr) {
                thrown = name;
            }
            if (std::strcmp(name, ".?AVexception@std@@") == 0) {
                what = reinterpret_cast<const std::exception*>(object + type[2])->what();
            }
        }
        std::snprintf(out, size, "uncaught C++ exception %s: %s", thrown != nullptr ? thrown : "?",
                      what != nullptr ? what : "(not a std::exception)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    tDescribingException = false;
}

#if defined(__clang__)
__attribute__((no_sanitize("address", "undefined")))
#endif
LONG CALLBACK crash_handler(EXCEPTION_POINTERS* info) {
    if (tDescribingException) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    // A C++ exception, logged where it is thrown (the first 32): one thrown on the game's own stacks cannot unwind
    // through them and ends the process before any filter runs. Handled or not, the line says what was thrown.
    if (code == 0xE06D7363u) {
        static std::atomic<unsigned> logged{0u};
        if (logged.fetch_add(1u, std::memory_order_relaxed) < 32u) {
            char text[512];
            describe_cpp_exception(info->ExceptionRecord, text, sizeof(text));
            char line[640];
            std::snprintf(line, sizeof(line), "thrown: %s (thread %lu)", text + std::strlen("uncaught "),
                          GetCurrentThreadId());
            log_line("exception:", line);
            void* frames[16];
            const USHORT count = RtlCaptureStackBackTrace(1, 16, frames, nullptr);
            const auto exe = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
            for (USHORT f = 0; f < count; ++f) {
                const auto at = reinterpret_cast<std::uintptr_t>(frames[f]);
                std::snprintf(line, sizeof(line), "Nebula.exe+0x%llx", static_cast<unsigned long long>(at - exe));
                log_line("thrown from:", line);
            }
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    // STATUS_HEAP_CORRUPTION: a heap found its own records broken. ntdll raises it inside its own __except, whose
    // filter ends the process without calling the unhandled-exception filter, so this handler is the only code of the
    // process that sees it. It is raised from ntdll whichever code broke the heap, and the process ends after it
    // whoever handles it: reported here for any module, with the private memory (the heaps) in the dump.
    if (code == kHeapCorruption) {
        HMODULE owner = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(info->ExceptionRecord->ExceptionAddress), &owner)) {
            owner = GetModuleHandleW(L"ntdll.dll");
        }
        if (gCrashing.exchange(1) != 0) {
            // Another fault is being written: passed on, this one would end the process mid-write. The writer's own
            // is passed on (nothing would be left to wait for).
            if (GetCurrentThreadId() != gCrashWriterThread.load() && gCrashDone != nullptr) {
                WaitForSingleObject(gCrashDone, 60000);
                Sleep(INFINITE);
            }
            return EXCEPTION_CONTINUE_SEARCH;
        }
        gCrashForeign = true;
        report_fatal_exception(info, owner);
    }
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION &&
        code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_INT_OVERFLOW &&
        code != EXCEPTION_IN_PAGE_ERROR) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    // Only faults in the game module or this executable: drivers and system libraries handle their own. ST8: an in-page
    // error in a view of the game content's file is the drive's, whichever code touched it (the C runtime's copy, a
    // driver uploading a texture from the view): reported here as the content unreadable.
    HMODULE owner = nullptr;
    const bool found_owner = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                                static_cast<LPCWSTR>(info->ExceptionRecord->ExceptionAddress), &owner) != FALSE;
    const bool store_unreadable = code == EXCEPTION_IN_PAGE_ERROR && info->ExceptionRecord->NumberParameters >= 2 &&
                                  galaxy::assets::in_store_view(info->ExceptionRecord->ExceptionInformation[1]);
    if (!store_unreadable &&
        (!found_owner || (owner != GetModuleHandleW(nullptr) && owner != static_cast<HMODULE>(gModule.module) &&
                          galaxy::mods::plugin_at(info->ExceptionRecord->ExceptionAddress) == nullptr))) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (gCrashing.exchange(1) != 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    report_fatal_exception(info, owner);
}

// abort(), which std::terminate calls for an uncaught C++ exception: no exception filter sees it. Logs what was
// thrown, when that is why, and writes the dump from the aborting thread's context.
void abort_handler(int) {
    static char what[640];
    const char* text = "abort";
    if (const std::exception_ptr active = std::current_exception()) {
        try {
            std::rethrow_exception(active);
        } catch (const std::exception& error) {
            std::snprintf(what, sizeof(what), "uncaught exception: %s", error.what());
            text = what;
        } catch (...) {
            text = "uncaught exception of unknown type";
        }
    }
    if (gCrashing.exchange(1) == 0) {
        crash_note("crash:", text);
        gather_crash_facts(galaxy::crash::Facts::Kind::Abort, text);
        CONTEXT context{};
        RtlCaptureContext(&context);
        EXCEPTION_RECORD record{};
        record.ExceptionCode = 0xE0000003u;  // not a system code: marks the dump as an abort
        record.ExceptionAddress = _ReturnAddress();
        EXCEPTION_POINTERS pointers{&record, &context};
        report_crash(&pointers);
    } else {
        log_line("crash:", text);  // another crash is being written: this one is only said
    }
    galaxy::whole_lines::flush(1000u);
    TerminateProcess(GetCurrentProcess(), 3);
    std::_Exit(3);
}

// The last filter: an exception no frame handled, of any kind. A C++ exception that leaves a thread through C or
// system frames reaches no terminate handler, so without this filter the process would end with 0xE06D7363 and no
// line or dump.
LONG WINAPI unhandled_filter(EXCEPTION_POINTERS* info) {
    if (gCrashing.exchange(1) != 0) {
        // Another thread's fault is being written: this one waits for the dump and the report (the process ends
        // after them), so the first fault's dump is whole. Passed on, the system would end the process mid-write (an
        // empty dump). The writer's own fault is passed on: nothing would be left to wait for.
        if (GetCurrentThreadId() != gCrashWriterThread.load() && gCrashDone != nullptr) {
            // Said by the writer (log_crash_notes): this thread too may hold the heap's lock.
            gCrashSecondCode.store(info->ExceptionRecord->ExceptionCode, std::memory_order_relaxed);
            gCrashSecondThread.store(GetCurrentThreadId(), std::memory_order_release);
            WaitForSingleObject(gCrashDone, 60000);
            Sleep(INFINITE);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    HMODULE owner = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(info->ExceptionRecord->ExceptionAddress), &owner);
    // The module the fault is in and its offset, so a line names the place without the dump (a system module's
    // fault reads as d3d12core.dll+0x1810, not as a bare address that moves every start).
    char place[MAX_PATH + 32] = "";
    if (owner != nullptr) {
        wchar_t module[MAX_PATH];
        const DWORD n = GetModuleFileNameW(owner, module, MAX_PATH);
        const wchar_t* name = module;
        for (DWORD i = 0; i < n; i++) {
            if (module[i] == L'\\' || module[i] == L'/') {
                name = module + i + 1;
            }
        }
        std::snprintf(place, sizeof(place), " (%ls+0x%llX)", n != 0 ? name : L"?",
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress) -
                                                      reinterpret_cast<uintptr_t>(owner)));
    }
    char text[512];
    const bool cpp = info->ExceptionRecord->ExceptionCode == 0xE06D7363u;
    if (cpp) {
        describe_cpp_exception(info->ExceptionRecord, text, sizeof(text));
    } else {
        std::snprintf(text, sizeof(text), "unhandled exception 0x%08lX at 0x%p%s", info->ExceptionRecord->ExceptionCode,
                      info->ExceptionRecord->ExceptionAddress, place);
    }
    char line[640];
    std::snprintf(line, sizeof(line), "%s (thread %lu)", text, GetCurrentThreadId());
    crash_note("crash:", line);
    gather_crash_facts(cpp ? galaxy::crash::Facts::Kind::Exception : galaxy::crash::Facts::Kind::Fault, line,
                       !cpp && owner != nullptr && owner == static_cast<HMODULE>(gModule.module),
                       info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW);
    gCrashFacts.game_data_unreadable = info->ExceptionRecord->ExceptionCode == EXCEPTION_IN_PAGE_ERROR &&
                                       info->ExceptionRecord->NumberParameters >= 2 &&
                                       galaxy::assets::in_store_view(info->ExceptionRecord->ExceptionInformation[1]);
    if (!cpp) {
        note_crash_plugin(info);
        if (gCrashFacts.plugin_mod.empty()) {
            note_foreign_module(info);
        }
    }
    gCrashForeign = !cpp && owner != GetModuleHandleW(nullptr) && owner != static_cast<HMODULE>(gModule.module);
    report_crash(info);
    galaxy::whole_lines::flush(1000u);
    TerminateProcess(GetCurrentProcess(), 4);
    std::_Exit(4);
}

#if defined(NEBULA_HOST_RENDERER)
// Nebula --crash-report <file>: the report of an instance that stopped (report_crash_facts), shown by this new
// process. The technical details stay in the file, which the dialog offers to show.
// The language folder whose words the crash dialog uses: the player's setting, for Auto (or settings that do not load,
// the reason for some reports) the system's (galaxy::host_text_language).
std::string crash_dialog_language() {
    try {
        galaxy::load_runtime_settings_from_file();
    } catch (const std::exception&) {
    }
    return galaxy::host_text_language();
}

std::wstring wide_of(std::string_view text) {
    std::wstring wide(static_cast<std::size_t>(
                          MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0)),
                      L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()));
    return wide;
}

// The crash and stall questions answered from a controller as well as the mouse and the keys (galaxy/input/crash_choice.h):
// while the message box is open a thread reads every controller each 16 ms (XInput's slots and the HID controllers, in
// the overlay's button word) and moves the box's focus between Yes and No, or presses the button chosen.
BOOL CALLBACK find_message_box(HWND window, LPARAM found) {
    wchar_t name[16] = {};
    if (GetClassNameW(window, name, 16) > 0 && std::wcscmp(name, L"#32770") == 0) {
        *reinterpret_cast<HWND*>(found) = window;
        return FALSE;
    }
    return TRUE;
}

int pad_message_box(const wchar_t* text, const wchar_t* caption, UINT flags) {
    const DWORD box_thread = GetCurrentThreadId();
    std::atomic<bool> closed{false};
    std::thread pads([box_thread, &closed] {
        galaxy::host::ensure_controller_hid_started();
        galaxy::input::CrashChoice choice;
        bool shown_yes = true;
        std::vector<galaxy::host::HidPadState> hid;
        while (!closed.load(std::memory_order_acquire)) {
            HWND box = nullptr;
            EnumThreadWindows(box_thread, find_message_box, reinterpret_cast<LPARAM>(&box));
            if (box != nullptr) {
                std::uint16_t buttons = 0u;
                for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
                    XINPUT_STATE state{};
                    // XInput's buttons are the overlay's word as they come.
                    if (XInputGetState(slot, &state) == ERROR_SUCCESS) buttons |= state.Gamepad.wButtons;
                }
                const std::size_t count = galaxy::host::read_hid_pads(hid, galaxy::host::HidRead::Look);
                for (std::size_t i = 0; i < count; ++i) {
                    buttons |= galaxy::input::settings_pad_buttons(hid[i].scheme, hid[i].decoded.buttons);
                }
                const galaxy::input::CrashAnswer answer = galaxy::input::crash_choice_step(choice, buttons);
                if (answer != galaxy::input::CrashAnswer::None) {
                    const int id = answer == galaxy::input::CrashAnswer::Yes ? IDYES : IDNO;
                    PostMessageW(box, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(box, id)));
                    return;
                }
                if (choice.yes_focused != shown_yes) {
                    shown_yes = choice.yes_focused;
                    PostMessageW(box, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(GetDlgItem(box, shown_yes ? IDYES : IDNO)), TRUE);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
    const int answer = MessageBoxW(nullptr, text, caption, flags);
    closed.store(true, std::memory_order_release);
    pads.join();
    return answer;
}

int show_crash_report_dialog() {
    ::galaxy::win::set_process_dpi_awareness_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (args == nullptr) return 1;
    const fs::path file = count >= 3 ? fs::path(args[2]) : fs::path();
    LocalFree(args);
    std::string text;
    if (FILE* in = file.empty() ? nullptr : _wfopen(file.c_str(), L"rb")) {
        char buffer[4096];
        std::size_t n = 0;
        while ((n = std::fread(buffer, 1, sizeof(buffer), in)) > 0) text.append(buffer, n);
        std::fclose(in);
    }
    if (text.empty()) return 1;
    if (const std::size_t technical = text.find("\nTechnical details:"); technical != std::string::npos) {
        text.resize(technical);
    }
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    const std::string language = crash_dialog_language();
    text = galaxy::crash::translated_report(text, language);
    text += "\n\n";
    text += galaxy::crash::translated("Open the folder with the report?", language);
    const std::wstring wide = wide_of(text);
    const std::wstring caption = wide_of(galaxy::crash::translated("Nebula stopped", language));
    if (pad_message_box(wide.c_str(), caption.c_str(), MB_ICONERROR | MB_YESNO | MB_SETFOREGROUND | MB_TOPMOST) == IDYES) {
        const std::wstring select = L"/select,\"" + file.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", select.c_str(), nullptr, SW_SHOWNORMAL);
    }
    return 0;
}
#endif

#if defined(_WIN32)
// ST1's dump of a stall, once a run. The watch loop asks for it on a thread of its own and reads the answer on a later
// tick: the loop is the window's on Windows, and a dump of a big process on a loaded machine has taken past 30 s
// (device-lost-busy-cpu, rc4g: the window went unanswered meanwhile and the next tick read the wait as sleep). The
// thread writes the answer's fields, then kAnswered (release); the loop reads them after it (acquire).
struct StallDump {
    enum State : int { kIdle, kWriting, kAnswered, kTold };
    static constexpr DWORD kWaitMs = 120000u;  // the watcher's own bound; nothing waits on it but its own thread
    std::atomic<int> state{kIdle};
    galaxy::crash_watch::Result written = galaxy::crash_watch::Result::kFailed;
    wchar_t path[galaxy::crash::kCrashPathChars] = {};
    DWORD error = 0;
    DWORD snapshot = 0;
    std::chrono::steady_clock::time_point asked{};
    std::chrono::steady_clock::time_point answered{};  // when write_dump returned, on the dump's thread
    uint32_t frames_asked = 0;
    char facts[384] = {};
};
StallDump gStallDump;

// The answer's line: the dump (or why there is none), how long the watcher took, and the frame the game is at now.
std::string stall_dump_answer(uint32_t frames_now) {
    const long long took_ms = std::chrono::duration_cast<std::chrono::milliseconds>(gStallDump.answered - gStallDump.asked).count();
    char text[MAX_PATH + 256];
    std::snprintf(text, sizeof(text), "the stall's dump: %s %ls (0x%08lX, snapshot 0x%08lX), answered in %lld ms; the game %s (frame %u)",
                  gStallDump.written == galaxy::crash_watch::Result::kWritten ? "every thread's stack in" : "no stall dump",
                  file_name_of(gStallDump.path), gStallDump.error, gStallDump.snapshot, took_ms,
                  frames_now != gStallDump.frames_asked ? "has made frames since" : "has made none since", frames_now);
    return text;
}

// The loop's end: a dump still being written is waited for (to its own bound), so its file is whole and said.
void finish_stall_dump() {
    if (gStallDump.state.load(std::memory_order_acquire) != StallDump::kWriting) return;
    const auto bound = gStallDump.asked + std::chrono::milliseconds(StallDump::kWaitMs) + std::chrono::seconds(1);
    while (gStallDump.state.load(std::memory_order_acquire) == StallDump::kWriting && std::chrono::steady_clock::now() < bound) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (gStallDump.state.load(std::memory_order_acquire) == StallDump::kAnswered) {
        gStallDump.state.store(StallDump::kTold, std::memory_order_relaxed);
        log_line("host:", stall_dump_answer(gGameFrames.load(std::memory_order_relaxed)).c_str());
        if (gCrashing.load() == 0) {
            gather_crash_facts(galaxy::crash::Facts::Kind::Hang, gStallDump.facts);
            report_crash_facts(gStallDump.written == galaxy::crash_watch::Result::kWritten ? gStallDump.path : nullptr, false);
        }
    }
}
#endif

// ST1: the player is asked, on a thread of its own (the loop that found the stall goes on watching), whether to start
// again. Yes: the loop ends the game with a new start (finish_and_exit(true), whose waits are each bounded).
std::atomic<bool> gHangRestart{false};
void hang_offer() {
#if defined(NEBULA_HOST_RENDERER)
    std::thread([] {
        const std::string language = crash_dialog_language();
        const std::wstring text = wide_of(galaxy::crash::translated(
            "NEB-N05: No new frame has been rendered for 10 seconds.\n\nRestart Nebula? Your progress up to the last save is safe. A crash report has been saved.",
            language));
        const std::wstring caption = wide_of(galaxy::crash::translated("Nebula stopped responding", language));
        if (pad_message_box(text.c_str(), caption.c_str(), MB_ICONWARNING | MB_YESNO | MB_SETFOREGROUND | MB_TOPMOST) == IDYES) {
            gHangRestart.store(true, std::memory_order_release);
        }
    }).detach();
#endif
}

void install_crash_reporter() {
    // The crash folder in a fixed buffer now, and who the dumps are for: the crash path makes no path on the heap.
    (void)crash_folder_fixed();
    keep_module_folders();
    gDumpPolicy.test_run = !::galaxy::launch_args().extensions.empty();
    std::error_code missing;
    gDumpPolicy.opted_in = fs::exists(crash_folder() / "full-dumps.txt", missing);
    if (gDumpPolicy.opted_in) {
        log_line("crash:", "full dumps: the player asked for them (full-dumps.txt in the crash folder)");
    }
    (void)galaxy::host::set_thread_stack_guarantee();  // ST4: the main thread's own (the reporter starts on it)
    gCrashRequest = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    gCrashDone = CreateEventW(nullptr, FALSE, FALSE, nullptr);
#if defined(NEBULA_HOST_RENDERER)
    galaxy::crash_watch::start(crash_folder(), kStart, galaxy::render::os_hdr::list_path());
#else
    galaxy::crash_watch::start(crash_folder(), kStart);
#endif
    std::thread(crash_writer).detach();
    AddVectoredExceptionHandler(0, crash_handler);  // last: the module's own handlers (division, stack guards) first
    SetUnhandledExceptionFilter(unhandled_filter);  // whatever no frame handled, C++ exceptions included
    std::signal(SIGABRT, abort_handler);            // process-wide in the UCRT, unlike set_terminate
}
#endif

// The settings' first opening asks whether the vendors' files are the pinned ones (DLSS and XeSS: up to 200 MB to hash, 0.6 s
// of a fast processor on the game's thread). They are looked at here, once the game draws, on a thread that takes only the
// processor's and the disk's idle time; the menu finds the answers in memory (vendor_download::installed). Opened before this
// is through, it reads what is left by itself. Direct3D 11 runs none of them, so nothing is read there.
#if defined(NEBULA_HOST_RENDERER)
void look_at_vendor_files() {
#if defined(_WIN32) && !defined(NEBULA_GPU_D3D11)
    std::thread([] {
        galaxy::host::lower_current_thread_priority();
        (void)SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        namespace window = galaxy::render::host_window;
        (void)window::dlss_files_present();
        (void)window::dlss_rr_files_present();
        (void)window::frame_generation_files_present();
        (void)window::xess_files_present();
    }).detach();
#endif
}
#endif

#if defined(_WIN32)
// The stack that called a fatal, as module + offset (no folder names).
void log_fatal_stack() {
    void* frames[32];
    const USHORT count = RtlCaptureStackBackTrace(1, 32, frames, nullptr);
    for (USHORT i = 0; i < count; i++) {
        HMODULE module = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<const char*>(frames[i]), &module)) {
            K32GetModuleBaseNameA(GetCurrentProcess(), module, name, MAX_PATH);
        }
        char line[MAX_PATH + 32];
        std::snprintf(line, sizeof(line), "%s+0x%llx", name,
                      static_cast<unsigned long long>(static_cast<const char*>(frames[i]) - reinterpret_cast<const char*>(module)));
        log_line("fatal stack:", line);
    }
}
#endif

void svc_fatal(void*, const char* text) {
    log_line("fatal:", text);
#if defined(_WIN32)
    log_fatal_stack();
#endif
    gather_crash_facts(galaxy::crash::Facts::Kind::GameFatal, text);
#if defined(_WIN32)
    if (gCrashing.exchange(1) == 0) {
        report_crash(nullptr);
    }
#else
    report_crash_facts({});
#endif
    galaxy::whole_lines::flush();
    std::_Exit(3);
}

#if defined(_WIN32)
// Arguments a restart adds to this start's command line (--gpu-start-retry).
std::wstring gRestartArguments;
#else
// main's arguments as given: a restart (finish_and_exit) starts with them again.
char** gArgv = nullptr;
#if defined(NEBULA_HOST_RENDERER) && (defined(__linux__) || (defined(__APPLE__) && TARGET_OS_OSX)) && !defined(__ANDROID__)
#define NEBULA_HOST_START_AGAIN 1
// Arguments a restart adds after main's (read in order: a later value wins).
std::vector<std::string> gRestartExtra;
#endif
#endif

#if defined(NEBULA_HOST_RENDERER) && defined(NEBULA_DIAG_REPORTS)
// The settings menu's Send to developer (ui/benchmark_menu.h): the result's report, sealed and sent once, on a thread of
// its own; the menu shows how it ended.
void send_benchmark_report(const fs::path& result) {
    std::thread([result] {
        const galaxy::diag::SendResult sent = galaxy::diag::send_report_file(result, false);
        log_line("diag:", sent.line.c_str());
        using galaxy::ui::benchmark_menu::SendOutcome;
        SendOutcome outcome = SendOutcome::NotMade;
        if (sent.exit == galaxy::diag::kOk || sent.exit == galaxy::diag::kAlreadySent) {
            outcome = SendOutcome::Sent;
        } else if (sent.exit == galaxy::diag::kNetwork) {
            outcome = SendOutcome::NoConnection;
        } else if (sent.exit == galaxy::diag::kRefused) {
            outcome = sent.status == 429 ? SendOutcome::TooMany
                      : sent.status == 503 ? SendOutcome::ServerBusy
                                           : SendOutcome::Refused;
        }
        galaxy::ui::benchmark_menu::report_sent(outcome, sent.line);
    }).detach();
}

#if defined(_WIN32) || defined(NEBULA_HOST_START_AGAIN)
#define NEBULA_HOST_SHOW_REPORT 1
// A file in the desktop's own viewer (the file kind's app, open, xdg-open), in a process of its own that this one does
// not wait for.
void show_file(const fs::path& file) {
#if defined(_WIN32)
    ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
#if defined(__APPLE__)
    const char* const tool = "/usr/bin/open";
#else
    const char* const tool = "xdg-open";
#endif
    std::string path = file.string();
    std::string name = tool;
    char* const argv[] = {name.data(), path.data(), nullptr};
    const pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {  // the viewer's opener, adopted by init: no child of the game is left behind
            for (int fd = 3; fd < 1024; ++fd) close(fd);
            execvp(tool, argv);
        }
        _exit(0);
    }
    if (child > 0) (void)waitpid(child, nullptr, 0);
#endif
}

// The send question's What is sent: exactly what a send seals, written beside the result and opened in the viewer.
void show_benchmark_report(const fs::path& result) {
    std::string report;
    const galaxy::diag::SendResult preview = galaxy::diag::report_preview(result, false, report);
    fs::path shown = result;
    shown += ".report.json";
    if (preview.exit == galaxy::diag::kOk && galaxy::io::write_file_atomically(shown, report)) {
        show_file(shown);
    } else {
        log_line("diag:", preview.line.c_str());
    }
}
#endif
#endif

// --start-check-resize WxH: the start check sizes its window to W x H points at its middle frame, as a player dragging
// its edge (P-345). 0 x 0: not asked.
unsigned gStartCheckResizeWidth = 0u;
unsigned gStartCheckResizeHeight = 0u;

// An argument a restart adds (each a word of its own).
[[maybe_unused]] void add_restart_argument(const fs::path& argument) {
#if defined(_WIN32)
    gRestartArguments += L" \"" + argument.wstring() + L"\"";
#elif defined(NEBULA_HOST_START_AGAIN)
    gRestartExtra.push_back(argument.string());
#else
    (void)argument;
#endif
}

// Official Dev Mode's session, taken at this start, handed on to the start that takes over (take_dev_session).
void hand_on_dev_session();
// The same for a program this process starts and waits for in its place (hand_off_to): its session file. Empty: Dev
// Mode is off. Nullopt: it is on and no session could be written.
std::optional<fs::path> dev_session_for_sibling();

#if defined(NEBULA_HOST_RENDERER)
// The renderer: the game's records reach it in frames (render_frame at the game's frame end and, while the start runs
// ahead, at the frame, which also presents). All of this runs on the simulation thread, where the game makes these
// calls.
std::atomic<uint64_t> gSubmissions{0};  // render_frame calls with commands: the renderer's frame index

galaxy::host::NativeGameAudio* gAudio = nullptr;

void submit_frame_unchecked(bool present, bool black, bool list_shows = false) {
    galaxy::render::render_frame(present, black, list_shows);
    gSubmissions.fetch_add(1, std::memory_order_relaxed);
}

#if defined(NEBULA_HOST_SDL) && defined(__linux__) && !defined(__ANDROID__)
// The game's window (the host has one), or null.
SDL_Window* start_check_window() {
    int count = 0;
    SDL_Window** const windows = SDL_GetWindows(&count);
    SDL_Window* const window = windows != nullptr && count > 0 ? windows[0] : nullptr;
    SDL_free(windows);
    return window;
}
#endif

// --start-check N (the push workflow's check, docs/plan/01-AGENT-1-ENGINE.md E0.3): the program's own start without the
// game's files, on a computer with no game data and perhaps no graphics card. The settings, the window and the renderer
// start (a software adapter is allowed in this mode alone), then N frames go through the frame walk and the present as
// the game's do: the picture cleared, then a triangle drawn over it by a written program of the game's (the shape
// program and the vertex colour, the pipeline the mods' triangles take), so the pipeline is made and its shaders run on
// a machine with no game data (P-346). Exit 0: every frame was walked, at least one picture shown and the triangle drawn;
// 3: the renderer did not start; 4: no picture was shown; 5: the renderer kept a frame for 10 seconds; 6 (Apple): the
// display clock gave vsyncs while held, or none once let go; 7 (desktop Linux): the swap chain's size is not the window's
// size in pixels at the end (after --start-check-resize's resize too: Wayland's scaled outputs, P-345); 8: pictures were
// shown but the triangle was never drawn (its pipeline refused or not made). A crash ends it as a crash.
int run_start_check(unsigned frames) {
    // The two clocks the host knows, side by side (frame_due.h): equal on a machine that never slept (GitHub's), hours apart on a
    // Mac that has. The program keeps its moments on the runtime's clock only.
    std::printf("start check: clocks: steady_clock %lld ms, runtime clock %lld ms\n",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count()),
                static_cast<long long>(galaxy::qpc_to_ns(galaxy::qpc_now()) / 1'000'000));
    try {
        galaxy::render::load_render_config_from_file();
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "start check: the settings did not load: %s\n", failure.what());
        return 3;
    }
    const galaxy::render::RenderConfig config = galaxy::render::get_render_config();
    if (!galaxy::render::initialize(static_cast<int>(config.window_width), static_cast<int>(config.window_height))) {
        std::fprintf(stderr, "start check: the renderer did not start: %s\n", galaxy::render::startup_failure().c_str());
        return 3;
    }
    galaxy::render::set_frame_end_presents(true);
    galaxy::render::count_every_draw(true);
    // The triangle: the shape program's three corners of three colours (shape_instances.hlsl SHAPE_TRIANGLE), coloured by
    // vertex_color.hlsl (its alpha reference -1: always drawn), opaque, in eye space under one identity matrix, through an
    // orthographic view whose units are the picture's (-1 to 1 across and up).
    NebulaPipelineDesc desc{};
    desc.vertex = NEBULA_PROGRAM_SITE | static_cast<std::uint64_t>(NEBULA_SHADER_SHAPE_INSTANCES) << 1;
    desc.pixel = NEBULA_PROGRAM_SITE | static_cast<std::uint64_t>(NEBULA_SHADER_VERTEX_COLOR) << 1;
    desc.state = NEBULA_STATE_BLEND(NEBULA_BLEND_REPLACE, NEBULA_FACTOR_ONE, NEBULA_FACTOR_ZERO) |
                 NEBULA_STATE_CULL(NEBULA_CULL_NONE) | NEBULA_STATE_COLOR_WRITE;
    desc.position_stride = sizeof(NebulaShapeInstance);  // no vertex streams: the rows are the instance's
    auto& registries = galaxy::render::registries();
    const std::uint32_t pipeline = registries.pipeline_register(desc, nullptr);
    NebulaShapeInstance triangle{};
    triangle.kind = NEBULA_SHAPE_TRIANGLE;
    const float corners[3][2] = {{-0.5f, -0.5f}, {0.5f, -0.5f}, {0.0f, 0.5f}};
    float* const places[3] = {triangle.origin, triangle.a, triangle.b};
    for (unsigned c = 0u; c < 3u; ++c) {
        places[c][0] = corners[c][0];
        places[c][1] = corners[c][1];
    }
    triangle.color0 = 0xE04030FFu;
    triangle.color1 = 0x40E060FFu;
    triangle.count = 0x4060F0FFu;
    float shape_rows[sizeof(NebulaShapeInstance) / 16u][4]{};
    std::memcpy(shape_rows, &triangle, sizeof(triangle));
    const float material_rows[1][4] = {{-1.0f, 0.0f, 0.0f, 0.0f}};
    NebulaFrameConstants constants{};
    constants.slot = NEBULA_NONE32;
    constants.pixel_rows = 1u;
    constants.rows = material_rows;
    constants.instance = NEBULA_NONE32;
    constants.ambient = NEBULA_NONE32;
    constants.camera = NEBULA_NONE32;
    const float identity[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    const std::uint32_t every_joint = ~0u;
    NebulaFrameBlock block{};
    block.joints = identity;
    block.scale_flags = &every_joint;
    block.joint_count = 1u;
    block.slot = 1u;
    block.generation = 1u;
    block.flags = NEBULA_BLOCK_EYE_SPACE;
    block.camera = NEBULA_NONE32;
    block.calc_mode = 1u;
    block.normals_from = NEBULA_NONE32;
    NebulaFrameView view{};
    for (unsigned r = 0u; r < 4u; ++r) {
        view.projection[r][r] = 1.0f;
    }
    view.projection[2][2] = 0.0f;
    view.projection[2][3] = 0.5f;  // halfway into the depth range: no plane cuts it
    view.orthographic = 1u;
    view.viewport[2] = NEBULA_FRAME_UNITS;
    view.viewport[3] = NEBULA_FRAME_UNITS;
    view.viewport[5] = 1.0f;
    view.scissor[2] = NEBULA_FRAME_UNITS;
    view.scissor[3] = NEBULA_FRAME_UNITS;
    NebulaFrameItem item{};
    item.mesh = sizeof(NebulaShapeInstance) / 16u;
    item.pipeline = pipeline;
    item.slot = 1u;
    item.generation = 1u;
    item.light_set = NEBULA_NONE32;
    item.ring_count = 1u;
    item.count = 3u;
    item.flags = NEBULA_ITEM_INSTANCES | NEBULA_ITEM_NO_CULL;
    // The frame: its whole picture cleared (colour and depth), the triangle drawn over it at the output's size, then shown.
    NebulaFramePass passes[3]{};
    passes[0].kind = NEBULA_PASS_CLEAR;
    passes[0].clear_channels = NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH;
    passes[0].clear_rgba = 0x204060FFu;
    passes[0].phase = 0xFFu;
    passes[1].kind = NEBULA_PASS_DRAW;
    passes[1].layer = NEBULA_LAYER_SCREEN;
    passes[1].phase = 0xFFu;
    passes[1].item_count = 1u;
    passes[2].kind = NEBULA_PASS_SHOW;
    passes[2].phase = 0xFFu;
    // Three lists in turn: the renderer reads the newest it walked and the one before (render_core.cpp
    // release_lists_before), and a list is written again only once the renderer has let go of it.
    NebulaFrameList lists[3]{};
    NebulaFrameItem items[3] = {item, item, item};  // the host orders a pass's items in its list: one each
    for (unsigned l = 0u; l < 3u; ++l) {
        NebulaFrameList& list = lists[l];
        list.passes = passes;
        list.pass_count = 3u;
        list.items = &items[l];
        list.item_count = 1u;
        list.views = &view;
        list.view_count = 1u;
        list.blocks = &block;
        list.block_count = 1u;
        list.constants = &constants;
        list.constants_count = 1u;
        list.instance_rows = shape_rows;
        list.instance_row_count = sizeof(NebulaShapeInstance) / 16u;
        list.released = 1u;
    }
    for (unsigned frame = 0u; frame < frames; ++frame) {
        galaxy::render::pump_messages();
#if defined(NEBULA_HOST_SDL) && (!defined(NEBULA_HOST_APPLE) || TARGET_OS_IPHONE)
        // The window's events, as the host's main loop takes them: the window follows its settings (borderless full screen),
        // and the pointer is hidden while it has the focus. The check reads both from the log. Not on the Mac, whose host has
        // its own window and is not looked at this way (its pump would toggle the window's full screen in this check). On
        // iOS the pump runs the main thread's run loop, as the game's loop does: the main queue's work (the touch test
        // steps, the controls) runs, and Core Animation commits the layer the pictures go to.
        galaxy::sdl::pump_events(0);
#endif
#if defined(NEBULA_HOST_SDL) && defined(__linux__) && !defined(__ANDROID__)
        if (frame == frames / 2u && gStartCheckResizeWidth != 0u) {
            if (SDL_Window* const window = start_check_window()) {
                const bool sized = SDL_SetWindowSize(window, static_cast<int>(gStartCheckResizeWidth), static_cast<int>(gStartCheckResizeHeight));
                (void)SDL_SyncWindow(window);  // the compositor's answer, before the frames that follow
                std::printf("start check: frame %u: the window asked for %u x %u points (%s)\n", frame, gStartCheckResizeWidth,
                            gStartCheckResizeHeight, sized ? "asked" : SDL_GetError());
            }
        }
#endif
        NebulaFrameList& list = lists[frame % 3u];
        const auto asked = std::chrono::steady_clock::now();
        while (nebula_frame_list_released(&list) == 0u) {
            if (std::chrono::steady_clock::now() - asked > std::chrono::seconds(10)) {
                std::fprintf(stderr, "start check: frame %u was not let go of in 10 seconds\n", frame - 3u);
                return 5;
            }
#if defined(NEBULA_HOST_SDL) && defined(NEBULA_HOST_APPLE) && TARGET_OS_IPHONE
            galaxy::sdl::pump_events(0);  // the main thread's run loop while it waits, as above
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        list.released = 0u;
        list.game_frame = frame + 1u;
        galaxy::render::attach_frame_list(&list);
        // The present asked with the list, as the game asks one each frame: a frame's end presents nothing while a
        // temporal upscaler or frame generation keeps its own time (render_core.cpp frame_end_present), so a check that
        // left the present to it showed no picture with FSR 3 or SGSR 2 chosen (P-365).
        submit_frame_unchecked(true, false);
    }
    galaxy::render::wait_for_render_idle();
    const galaxy::render::DisplayPresentStats shown = galaxy::render::display_present_stats();
    const std::uint64_t draws = galaxy::render::draws_counted();
    std::printf("start check: %u frames drawn, %llu pictures shown, the triangle drawn %llu times\n", frames,
                static_cast<unsigned long long>(shown.presented), static_cast<unsigned long long>(draws));
    if (shown.presented != 0u && draws == 0u) {
        std::fprintf(stderr, "start check: the triangle was never drawn: its pipeline was refused or never made\n");
        galaxy::whole_lines::flush();
        std::fflush(stdout);
        return 8;
    }
#if defined(NEBULA_HOST_SDL) && defined(__linux__) && !defined(__ANDROID__)
    // The swap chain against the window, in pixels (P-345): a scaled Wayland output gives the window's points and pixels
    // apart, and the swap chain must be the pixels (swapchain_extent.h), after a resize as at the start.
    if (SDL_Window* const window = start_check_window()) {
        int width = 0;
        int height = 0;
        const unsigned chain_width = galaxy::render::host_window::backbuffer_width;
        const unsigned chain_height = galaxy::render::host_window::backbuffer_height;
        if (SDL_GetWindowSizeInPixels(window, &width, &height) && width > 0 && height > 0) {
            // Full screen at a scale that is not whole: SDL's size is the points rounded, a pixel past the display's; the
            // swap chain is the display's own pixels, as the host gives them (desktop_display.h expected_window_pixels).
            galaxy::render::desktop_display::Pixels display_pixels{};
            const SDL_DisplayMode* const mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window));
            const double density = mode != nullptr && mode->pixel_density > 0.0f ? static_cast<double>(mode->pixel_density) : 1.0;
            if (mode != nullptr && mode->w > 0 && mode->h > 0) {
                display_pixels = {static_cast<unsigned>(std::lround(mode->w * density)),
                                  static_cast<unsigned>(std::lround(mode->h * density))};
            }
            const galaxy::render::desktop_display::Pixels expected = galaxy::render::desktop_display::expected_window_pixels(
                (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0u, display_pixels,
                {static_cast<unsigned>(width), static_cast<unsigned>(height)}, static_cast<double>(SDL_GetWindowPixelDensity(window)));
            const bool same = chain_width == expected.width && chain_height == expected.height;
            if (expected.width != static_cast<unsigned>(width) || expected.height != static_cast<unsigned>(height)) {
                std::printf("start check: full screen at a scale of %.4g: the window %d x %d pixels by SDL, the display's %u x %u\n",
                            density, width, height, expected.width, expected.height);
            }
            std::printf("start check: the swap chain is %u x %u, the window %u x %u pixels%s\n", chain_width, chain_height,
                        expected.width, expected.height, same ? ": the same" : ": they differ");
            if (!same) {
                galaxy::whole_lines::flush();
                std::fflush(stdout);
                return 7;
            }
        }
    }
#endif
    galaxy::whole_lines::flush();
#if defined(NEBULA_HOST_SDL) && defined(__APPLE__)
    // P-034: the display clock held for a second gives no vsyncs, and gives them again once let go (6 when not).
    if (shown.presented != 0u) {
        const int held = galaxy::sdl::check_display_clock_hold();
        std::fflush(stdout);
        if (held != 0) {
            return held;
        }
    }
#endif
    return shown.presented != 0u ? 0 : 4;
}

[[noreturn]] void finish_and_exit(bool restart);
// The start a restart asks for (host_window.h Restart): Android's activity reads it (start_again); the other hosts add
// its arguments (add_restart_argument) before finish_and_exit.
int gRestartKind = 1;

// The card has no memory free at the start: another program holds it for a moment. A new process tries again
// (--gpu-start-retry counts the tries), up to five times, two seconds apart; after that it is a fault to report.
bool retry_start_for_gpu_memory(const std::string& reason) {
#if defined(_WIN32)
    const unsigned count = ::galaxy::launch_args().gpu_start_retry;
    char out_of_memory[16];
    std::snprintf(out_of_memory, sizeof(out_of_memory), "0x%08lX", static_cast<unsigned long>(E_OUTOFMEMORY));
    const bool wanted = reason.find(out_of_memory) != std::string::npos || reason.find("VK_ERROR_OUT_OF") != std::string::npos ||
                        reason.find("VkResult -1") != std::string::npos || reason.find("VkResult -2") != std::string::npos;
    if (!wanted || count >= 5u) {
        return false;
    }
    gRestartArguments = L" --gpu-start-retry " + std::to_wstring(count + 1u);
    log_line("host: no graphics memory free at the start, trying again:", reason.c_str());
    std::this_thread::sleep_for(std::chrono::seconds(2));
    return true;
#else
    (void)reason;
    return false;
#endif
}

// The renderer's hard failures end the game with their line and a dump. Caught here: thrown on the game's stacks they
// could not unwind through its frames.
void submit_frame(bool present, bool black, bool list_shows = false) {
    try {
        submit_frame_unchecked(present, black, list_shows);
    } catch (const std::exception& error) {
        const std::string text = std::string("the renderer stopped: ") + error.what();
        svc_fatal(nullptr, text.c_str());
    }
}
#endif

// The stage the game reports before each 3D scene (game_stage): a crash report names it.

void svc_game_stage(void*, const char* name) {
    if (name != nullptr && gSceneStage != name) {
        gSceneStage = name;
        gCrashStage.write(gSceneStage);  // the crash handler's copy, read whole from any thread
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::rt::note_rt_stage(name);  // the tracer's row for the stage (render/core/rt_stages.h)
        galaxy::render::rt::note_rt_fluid_stage(name);  // and its water's pak (render/rt/rt_fluid_stage.h)
#endif
        // Another stage is loaded (the name comes with each 3D scene, so only a change is one): its first cycles are not
        // the hint session's measure of the work (Android, API 36).
        galaxy::host::perf_hint_workload_spike("stage load");
#if defined(NEBULA_HOST_RENDERER)
        // Nor are its first late pictures the pace the presents' depth is sized by (PresentDepth::quiet).
        galaxy::render::g_pacing_quiet_qpc.store(galaxy::qpc_now(), std::memory_order_relaxed);
#endif
    }
}

// The Discord application Nebula's status shows under ("Super Mario Galaxy").
constexpr const char* kDiscordClientId = "1562359210463727617";

// The game's message text as UTF-8 (message_text.h).
using galaxy::host::message_utf8;

#if defined(NEBULA_HOST_RENDERER)
std::atomic<bool> gInPlay{false};  // a file is in play on a stage (svc_presence)
std::atomic<bool> gTitleShown{false};  // the title has shown since the start (svc_presence)
// The result of a run in the game that ended (start_benchmark_here), opened over the title when it shows.
std::mutex gResultsMutex;
std::filesystem::path gResultsPending;
std::atomic<bool> gResultsWaiting{false};
std::atomic<uint32_t> gResultsFrame{0u};  // the game frame they open at (svc_frame_begun); 0 none
constexpr uint32_t kResultsAfterTitleFrames = 30u;
#endif

// What the player is doing, for Discord: the galaxy (or the file select) and the star, else the Power Stars.
void svc_presence(void*, const uint16_t* galaxy, const uint16_t* star, int32_t power_stars) {
    // The title or the file select: every mod's live pause ends (luma_system.h set_live_pause).
    if ((power_stars < 0 || galaxy == nullptr || galaxy[0] == 0) && ::galaxy::live_pause::end_all()) {
        log_line("mods:", "the live pause ends at the title");
    }
#if defined(NEBULA_HOST_RENDERER)
    // RecompLauncher: the first stage after the file select is a save loaded, before the scene's own unlocks.
    static std::atomic<bool> choosing{false};
    if (power_stars < 0) {
        choosing.store(true, std::memory_order_relaxed);
    } else if (galaxy != nullptr && galaxy[0] != 0 && choosing.exchange(false, std::memory_order_relaxed)) {
        galaxy::recomp::save_loaded(gGameFrames.load(std::memory_order_relaxed));
    }
    if (power_stars >= 0) {  // GameScene::start (the file select reports -1)
        galaxy::bench::scene_started();
        galaxy::host::perf_hint_workload_spike("scene start");  // the hint session's spike (Android, API 36)
    }
    // A file is in play on a stage (the title's stage has no galaxy name): the benchmark's question says what it loses.
    const bool title = power_stars >= 0 && (galaxy == nullptr || galaxy[0] == 0);
    gInPlay.store(power_stars >= 0 && !title, std::memory_order_relaxed);
    if (title) gTitleShown.store(true, std::memory_order_relaxed);
    // The title after a run in the game: its results open over it once it shows (svc_frame_begun).
    if (title && gResultsWaiting.exchange(false, std::memory_order_acq_rel)) {
        gResultsFrame.store(std::max(gGameFrames.load(std::memory_order_relaxed) + kResultsAfterTitleFrames, 1u),
                            std::memory_order_release);
    }
#endif
    galaxy::discord::Activity activity;
    if (power_stars < 0) {
        activity.details = "Choosing a file";
    } else {
        activity.details = message_utf8(galaxy);
        activity.state = message_utf8(star);
        if (activity.details.empty()) {
            activity.details = "At the title screen";  // the title's stage has no galaxy name
            activity.state.clear();
            static bool reached = false;
            if (!reached) {
                reached = true;
                boot_mark("title screen");
#if defined(NEBULA_HOST_RENDERER)
                // A mod on with code the player hasn't answered for (imported outside the game): its question now,
                // rather than its code staying off with nothing said. Never in a test's hidden start.
                if (!::galaxy::launch_args().started_hidden && !deterministic_mode() &&
                    galaxy::render::host_window::open_native_settings_for_waiting_code()) {
                    log_line("mods:", "a mod's code waits for the player's answer: the Mods page asks");
                }
#endif
            }
        } else if (activity.state.empty()) {
            activity.state = std::to_string(power_stars) + (power_stars == 1 ? " Power Star" : " Power Stars");
        }
    }
    static std::string last;
    const std::string line = activity.details + " | " + activity.state;
    if (line != last) {
        last = line;
        log_line("presence:", line.c_str());
    }
    galaxy::discord::set_activity(activity);
}

// A mod's session save (save.session, galaxy/session_saves.h): svc_save_request's first answer while one is on.
galaxy::SessionSaves gSessionSaves;

// An achievement the save data meets: unlocked once (achievements.ini), with its English name. The game names it in
// the played language itself (NebulaText). The headless host keeps no achievements.
int svc_achievement(void*, const char* id, uint16_t* name, uint32_t capacity) {
#if !defined(NEBULA_HOST_RENDERER)
    (void)id, (void)name, (void)capacity;
    return 0;
#else
    // A benchmark unlocks nothing, nor does a mod's session save: neither is the player's game.
    if (galaxy::bench::running() || gSessionSaves.mode() != NEBULA_SAVE_SESSION_OFF) return 0;
    const galaxy::achievements::Info* info = id != nullptr ? galaxy::achievements::find(id) : nullptr;
    if (info == nullptr || !galaxy::achievements::unlock(id)) return 0;
    uint32_t i = 0;
    for (; name != nullptr && i + 1u < capacity && info->name[i] != '\0'; ++i) {
        name[i] = static_cast<unsigned char>(info->name[i]);
    }
    if (name != nullptr && capacity != 0u) name[i] = 0u;
    log_line("achievement:", info->name);
    return 1;
#endif
}

// RetroAchievements (galaxy/retro_achievements.h). A benchmark and a mod's session save give it nothing: neither is the
// player's game.
uint32_t svc_retro_wanted(void*) {
#if defined(NEBULA_HOST_RENDERER)
    return galaxy::retro::wanted() && !galaxy::bench::running() && gSessionSaves.mode() == NEBULA_SAVE_SESSION_OFF ? 1u : 0u;
#else
    return 0u;
#endif
}

void svc_retro_frame(void*, const NebulaRetroState* state) {
#if defined(NEBULA_HOST_RENDERER)
    if (state != nullptr) galaxy::retro::frame(*state);
#else
    (void)state;
#endif
}

int32_t svc_retro_unlocked(void*, char* title, uint32_t capacity) {
#if defined(NEBULA_HOST_RENDERER)
    std::string text;
    if (title == nullptr || capacity == 0u || !galaxy::retro::take_unlock(text)) return 0;
    std::size_t bytes = std::min<std::size_t>(text.size(), capacity - 1u);
    while (bytes != 0u && bytes < text.size() && (static_cast<unsigned char>(text[bytes]) & 0xc0u) == 0x80u) --bytes;
    std::memcpy(title, text.data(), bytes);
    title[bytes] = '\0';
    return 1;
#else
    (void)title, (void)capacity;
    return 0;
#endif
}

int32_t svc_achievement_date(void*, const char* id) {
#if !defined(NEBULA_HOST_RENDERER)
    (void)id;
    return 0;
#else
    return id != nullptr ? galaxy::achievements::unlocked_date(id) : 0;
#endif
}

// The running mods' achievements (galaxy::mods). The headless host shows none.
int32_t svc_mod_achievement_count(void*) {
#if !defined(NEBULA_HOST_RENDERER)
    return 0;
#else
    return static_cast<int32_t>(std::min<std::size_t>(galaxy::mods::mod_achievement_count(), 1024u));
#endif
}

int32_t svc_mod_achievement(void*, int32_t index, const char** key, const char** name, const char** description, const char** mod,
                            int32_t* hidden) {
    const galaxy::mods::AchievementToAdd* achievement =
        index >= 0 && index < svc_mod_achievement_count(nullptr) ? galaxy::mods::mod_achievement(static_cast<std::size_t>(index)) : nullptr;
    if (achievement == nullptr) return 0;
    if (key != nullptr) *key = achievement->key.c_str();
    if (name != nullptr) *name = achievement->name.c_str();
    if (description != nullptr) *description = achievement->description.c_str();
    if (mod != nullptr) *mod = achievement->mod_name.c_str();
    if (hidden != nullptr) *hidden = achievement->hidden ? 1 : 0;
    return 1;
}

int32_t svc_mod_achievement_unlocked(void*) {
#if !defined(NEBULA_HOST_RENDERER)
    return -1;
#else
    const std::int32_t index = galaxy::mods::next_mod_achievement_unlocked();
    if (index >= 0) {
        if (const galaxy::mods::AchievementToAdd* achievement = galaxy::mods::mod_achievement(static_cast<std::size_t>(index))) {
            log_line("achievement:", achievement->key.c_str());
        }
    }
    return index;
#endif
}

#if defined(NEBULA_HOST_RENDERER)
void tell_recomp_mod_achievements();  // RecompLauncher's, below
#endif

// svc.achievements' half (nebula_game_api.h). The headless host keeps no achievements.
uint32_t svc_achievement_register(void*, const char* mod_id, const char* id, const char* name, const char* description,
                                  uint32_t hidden) {
#if !defined(NEBULA_HOST_RENDERER)
    (void)mod_id, (void)id, (void)name, (void)description, (void)hidden;
    return 0;
#else
    const bool taken = galaxy::mods::register_mod_achievement(mod_id, id, name, description, hidden != 0);
#if defined(NEBULA_HOST_RENDERER)
    if (taken) tell_recomp_mod_achievements();
#endif
    return taken ? 1u : 0u;
#endif
}

int32_t svc_achievement_mod_unlock(void*, const char* key) {
#if !defined(NEBULA_HOST_RENDERER)
    (void)key;
    return -1;
#else
    if (galaxy::bench::running()) return 0;
    return key != nullptr ? galaxy::mods::unlock_mod_achievement(key) : -1;
#endif
}

void svc_achievement_by(void*, const char* id, const char* by) {
#if defined(NEBULA_HOST_RENDERER)
    if (id != nullptr && by != nullptr) galaxy::achievements::set_unlocked_by(id, by);
#else
    (void)id, (void)by;
#endif
}

// The all-time counters the achievement board shows (stats.ini). The headless host keeps none.
void svc_stat_add(void*, const char* name, uint64_t delta) {
#if defined(NEBULA_HOST_RENDERER)
    // A benchmark counts nothing.
    // Nor is a session save's play the player's (save.session).
    if (name != nullptr && !galaxy::bench::running() && gSessionSaves.mode() == NEBULA_SAVE_SESSION_OFF) {
        galaxy::stats::add(name, delta);
    }
#else
    (void)name, (void)delta;
#endif
}

uint64_t svc_stat_get(void*, const char* name) {
#if defined(NEBULA_HOST_RENDERER)
    return name != nullptr ? galaxy::stats::get(name) : 0u;
#else
    (void)name;
    return 0u;
#endif
}

#if defined(NEBULA_HOST_RENDERER)
// The settings view as the game was last given it. The host owns the strings, the page names and the rows that
// NebulaSettingsView points at; they stay as they are until the content changes, and the revision counts the changes.
struct SettingsRowContent {
    std::string label;
    std::string value;
    uint32_t flags = 0;
    uint16_t slider_steps = 0;
    uint16_t slider_at = 0;
    std::string mii;
    std::shared_ptr<const galaxy::render::NativeSettingsPicture> thumb;
    bool operator==(const SettingsRowContent&) const = default;
};

struct SettingsContent {
    uint32_t open = 0;
    uint32_t page = 0;
    uint32_t controls_page = 0;
    uint32_t input = 0;
    uint32_t selected = 0;
    uint32_t selected_button = 0;
    uint32_t mod_list_count[2] = {0, 0};
    uint32_t status = 0;
    int32_t status_number = 0;
    std::vector<std::string> pages;
    std::vector<SettingsRowContent> rows;
    std::string help;
    uint32_t help_as_is = 0;
    std::string status_text;
    std::string long_text;
    // Held here while the view points at its pixels; the same pointer is the same picture.
    std::shared_ptr<const galaxy::render::NativeSettingsPicture> picture;
    uint32_t picture_header = 0;
    galaxy::render::NativeSettingsGraph graph;
    uint32_t scene_live = 0;
    uint32_t locked = 0;
    uint32_t pending = 0;
    std::vector<std::string> crumbs;
    uint32_t crumb_last_name = 0;
    uint32_t footer = 0;
    std::string footer_word;
    bool operator==(const SettingsContent&) const = default;
};

struct SettingsViewStorage {
    SettingsContent content;
    bool built = false;
    uint32_t revision = 0;
    // What the view points at, made from the content whenever it changes.
    std::vector<const char*> page_names;
    std::vector<NebulaSettingsRow> rows;
};

SettingsViewStorage g_settings_view;
// The game's reads of the menu's view in a row that found it open (svc_settings_view; 0 once one finds it closed): at 1
// the game has not yet drawn it, so a close then is the game's, not a press on it (svc_settings_input).
std::uint32_t g_settings_open_views = 0;
std::atomic<bool> gSettingsViewOpen{false};  // the menu is open (svc_settings_view): a live pause's controls go to it
#endif

#if defined(NEBULA_HOST_RENDERER)
static_assert(galaxy::kGameStepsPerSecond == NEBULA_STEPS_PER_SECOND, "the game and the host step at one rate");
static_assert(galaxy::ui::kChangesAPage == NEBULA_SETTINGS_LEAVE_LINES, "a page of the leave question's changes");
static_assert(static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::Preparing) == NEBULA_SETTINGS_STATUS_PREPARING &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::Arrange) == NEBULA_SETTINGS_STATUS_ARRANGE &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModAbout) == NEBULA_SETTINGS_STATUS_MOD_ABOUT &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModRemoveAsk) == NEBULA_SETTINGS_STATUS_MOD_REMOVE_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModForgetAsk) == NEBULA_SETTINGS_STATUS_MOD_FORGET_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModResetAsk) == NEBULA_SETTINGS_STATUS_MOD_RESET_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModColor) == NEBULA_SETTINGS_STATUS_MOD_COLOR &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::RetroPhone) == NEBULA_SETTINGS_STATUS_RETRO_PHONE &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsInput::Pick) == NEBULA_SETTINGS_PICK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsInput::Grid) == NEBULA_SETTINGS_GRID &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::BenchmarkAsk) == NEBULA_SETTINGS_STATUS_BENCHMARK_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::BenchmarkResults) ==
                  NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::BenchmarkSendAsk) ==
                  NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::RendererRestart) ==
                  NEBULA_SETTINGS_STATUS_RENDERER_RESTART &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::BenchmarkSending) ==
                  NEBULA_SETTINGS_STATUS_BENCHMARK_SENDING &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::BenchmarkSent) ==
                  NEBULA_SETTINGS_STATUS_BENCHMARK_SENT &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::BenchmarkSendFailed) ==
                  NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_FAILED &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::HdrCalibration) ==
                  NEBULA_SETTINGS_STATUS_HDR_CALIBRATION &&
              static_cast<unsigned>(galaxy::ui::hdr_calibration::Step::Peak) == NEBULA_HDR_STEP_PEAK &&
              static_cast<unsigned>(galaxy::ui::hdr_calibration::Step::Black) == NEBULA_HDR_STEP_BLACK &&
              static_cast<unsigned>(galaxy::ui::hdr_calibration::Step::PaperWhite) == NEBULA_HDR_STEP_PAPER_WHITE &&
              galaxy::ui::hdr_calibration::kStepMask == NEBULA_HDR_STEP_MASK &&
              galaxy::ui::hdr_calibration::kPlaceShift == NEBULA_HDR_PLACE_SHIFT &&
              galaxy::ui::hdr_calibration::kLastShift == NEBULA_HDR_LAST_SHIFT &&
              galaxy::ui::hdr_calibration::kFieldMask == NEBULA_HDR_FIELD_MASK &&
              galaxy::render::kHdrBoxSide == NEBULA_HDR_BOX_SIDE &&
              galaxy::render::kHdrBoxCentreY == NEBULA_HDR_BOX_CENTRE_Y &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::Leave) == NEBULA_SETTINGS_STATUS_LEAVE &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModsRestartAsk) == NEBULA_SETTINGS_STATUS_MODS_RESTART_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::KeepDisplay) == NEBULA_SETTINGS_STATUS_KEEP_DISPLAY &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::JoyCon) == NEBULA_SETTINGS_STATUS_JOYCON &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::DiagnosticsAsk) ==
                  NEBULA_SETTINGS_STATUS_DIAGNOSTICS_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::ModsCodeAsk) == NEBULA_SETTINGS_STATUS_MODS_CODE_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::XessAsk) == NEBULA_SETTINGS_STATUS_XESS_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::License) == NEBULA_SETTINGS_STATUS_LICENSE &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::KeepInput) == NEBULA_SETTINGS_STATUS_KEEP_INPUT &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::DenoiserAsk) == NEBULA_SETTINGS_STATUS_DENOISER_ASK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsStatus::DenoiserNotInstalled) ==
                  NEBULA_SETTINGS_STATUS_DENOISER_NOT_INSTALLED &&
              galaxy::render::kJoyConLeftBit == NEBULA_JOYCON_LEFT && galaxy::render::kJoyConRightBit == NEBULA_JOYCON_RIGHT &&
              galaxy::render::kJoyConLeftHeldBit == NEBULA_JOYCON_LEFT_HELD &&
              galaxy::render::kJoyConRightHeldBit == NEBULA_JOYCON_RIGHT_HELD &&
              galaxy::render::kJoyConPairedBit == NEBULA_JOYCON_PAIRED &&
              galaxy::render::kJoyConLeftPressesShift == NEBULA_JOYCON_LEFT_PRESSES_SHIFT &&
              galaxy::render::kJoyConRightPressesShift == NEBULA_JOYCON_RIGHT_PRESSES_SHIFT,
              "the settings statuses are numbered alike");
static_assert(static_cast<uint32_t>(galaxy::render::NativeSettingsInput::Open) == NEBULA_SETTINGS_OPEN &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsInput::Revert) == NEBULA_SETTINGS_REVERT &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsInput::MoveMod) == NEBULA_SETTINGS_MOVE_MOD &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsInput::SetValue) == NEBULA_SETTINGS_SET_VALUE,
              "the settings inputs are numbered alike");
static_assert(static_cast<uint32_t>(galaxy::render::NativeSettingsFooter::Page) == NEBULA_SETTINGS_FOOTER_PAGE &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsFooter::Done) == NEBULA_SETTINGS_FOOTER_DONE &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsFooter::Back) == NEBULA_SETTINGS_FOOTER_BACK &&
              static_cast<uint32_t>(galaxy::render::NativeSettingsFooter::None) == NEBULA_SETTINGS_FOOTER_NONE &&
              galaxy::render::kNativeSettingsCrumbsMax == NEBULA_SETTINGS_CRUMBS_MAX,
              "the settings footers are numbered alike");
#endif

// The settings menu for the game's own (NebulaSettingsMenu): the overlay's state, which the game draws from then on.
// The strings, the page names and the rows are held here, whole, until the next call. The revision changes whenever the
// content differs from the previous call's. The headless host has no settings menu: always closed, nothing pointed at.
void svc_settings_view(void*, NebulaSettingsView* view) {
    std::memset(view, 0, sizeof(*view));
#if defined(NEBULA_HOST_RENDERER)
    const galaxy::render::NativeSettingsView source = galaxy::render::native_settings_view();
    SettingsContent next;
    next.open = source.open ? 1u : 0u;
    g_settings_open_views = source.open ? g_settings_open_views + 1u : 0u;
    gSettingsViewOpen.store(source.open, std::memory_order_relaxed);
    next.page = source.page;
    next.pages = source.pages;
    next.controls_page = source.controls_page;
    next.input = source.input;
    const std::size_t total = source.rows.size();
    const std::size_t selected = std::min<std::size_t>(source.selected, total == 0u ? 0u : total - 1u);
    next.rows.reserve(total);
    for (std::size_t r = 0; r < total; ++r) {
        const galaxy::render::NativeSettingsViewRow& row = source.rows[r];
        SettingsRowContent& out = next.rows.emplace_back();
        out.label = row.label;
        out.value = row.value;
        out.mii = row.mii;
        out.thumb = row.thumb;
        out.flags = (row.heading ? NEBULA_SETTINGS_ROW_HEADING : 0u) |
                    (row.changes ? NEBULA_SETTINGS_ROW_CHANGES : 0u) | (row.name ? NEBULA_SETTINGS_ROW_NAME : 0u) |
                    (row.active ? NEBULA_SETTINGS_ROW_ACTIVE : 0u) |
                    (row.label_name ? NEBULA_SETTINGS_ROW_LABEL_NAME : 0u) |
                    (row.buttons ? NEBULA_SETTINGS_ROW_BUTTONS : 0u) |
                    (row.mod_list == 1u ? NEBULA_SETTINGS_ROW_MOD_OFF : 0u) |
                    (row.mod_list == 2u ? NEBULA_SETTINGS_ROW_MOD_ON : 0u) | (row.held ? NEBULA_SETTINGS_ROW_HELD : 0u) |
                    (row.slider_steps != 0u ? NEBULA_SETTINGS_ROW_SLIDER : 0u) |
                    (row.inputs ? NEBULA_SETTINGS_ROW_BINDING : 0u) |
                    (row.shared ? NEBULA_SETTINGS_ROW_SHARED : 0u) | (row.changed ? NEBULA_SETTINGS_ROW_CHANGED : 0u) |
                    (row.off ? NEBULA_SETTINGS_ROW_OFF : 0u) |
                    (row.swatch ? NEBULA_SETTINGS_ROW_SWATCH : 0u) | (row.card ? NEBULA_SETTINGS_ROW_CARD : 0u) |
                    (row.chosen ? NEBULA_SETTINGS_ROW_CHOSEN : 0u);
        out.slider_steps = static_cast<uint16_t>(row.slider_steps);
        out.slider_at = static_cast<uint16_t>(row.slider_at);
        if (row.mod_list != 0u && row.mod_list <= 2u && !row.heading) ++next.mod_list_count[row.mod_list - 1u];
    }
    next.selected = static_cast<uint32_t>(selected);
    next.selected_button = source.selected_button;
    next.help = source.help;
    next.help_as_is = source.help_as_is ? 1u : 0u;
    next.status = static_cast<uint32_t>(source.status);
    next.status_number = source.status_number;
    next.status_text = source.status_text;
    next.long_text = source.long_text;
    next.picture = source.picture;
    next.picture_header = source.picture != nullptr && source.picture_header ? 1u : 0u;
    next.graph = source.graph;
    next.scene_live = galaxy::live_pause::active() ? 1u : 0u;  // a mod's live pause: the scene plays under the menu
    next.locked = source.locked ? 1u : 0u;
    next.pending = source.pending ? 1u : 0u;
    next.crumbs = source.crumbs;
    if (next.crumbs.size() > NEBULA_SETTINGS_CRUMBS_MAX) next.crumbs.resize(NEBULA_SETTINGS_CRUMBS_MAX);
    next.crumb_last_name = next.crumbs.empty() ? 0u : source.crumb_name_middle ? 2u : source.crumb_last_name ? 1u : 0u;
    next.footer = static_cast<uint32_t>(source.footer);
    next.footer_word = source.footer_word;

    SettingsViewStorage& held = g_settings_view;
    if (!held.built || !(next == held.content)) {
        held.content = std::move(next);
        held.built = true;
        ++held.revision;
        held.page_names.clear();
        for (const std::string& name : held.content.pages) held.page_names.push_back(name.c_str());
        held.rows.clear();
        for (const SettingsRowContent& row : held.content.rows) {
            held.rows.push_back(NebulaSettingsRow{row.label.c_str(), row.value.c_str(), row.flags, row.slider_steps, row.slider_at, row.mii.c_str(),
                                                   row.thumb != nullptr ? row.thumb->rgba.data() : nullptr,
                                                   static_cast<uint16_t>(row.thumb != nullptr ? row.thumb->width : 0u),
                                                   static_cast<uint16_t>(row.thumb != nullptr ? row.thumb->height : 0u)});
        }
    }
    const SettingsContent& content = held.content;
    view->open = content.open;
    view->page = content.page;
    view->page_count = static_cast<uint32_t>(held.page_names.size());
    view->pages = held.page_names.data();
    view->controls_page = content.controls_page;
    view->input = content.input;
    view->revision = held.revision;
    view->total_rows = static_cast<uint32_t>(held.rows.size());
    view->rows = held.rows.data();
    view->selected = content.selected;
    view->selected_button = content.selected_button;
    view->mod_list_count[0] = content.mod_list_count[0];
    view->mod_list_count[1] = content.mod_list_count[1];
    view->help = content.help.c_str();
    view->help_as_is = content.help_as_is;
    view->status = content.status;
    view->status_number = content.status_number;
    view->status_text = content.status_text.c_str();
    view->long_text = content.long_text.c_str();
    view->scene_live = content.scene_live;
    view->locked = content.locked;
    view->pending = content.pending;
    view->crumb_count = static_cast<uint32_t>(content.crumbs.size());
    for (std::size_t i = 0; i < content.crumbs.size(); ++i) view->crumbs[i] = content.crumbs[i].c_str();
    view->crumb_last_name = content.crumb_last_name;
    view->footer = content.footer;
    view->footer_word = content.footer_word.c_str();
    if (content.picture != nullptr && !content.picture->rgba.empty()) {
        view->picture = content.picture->rgba.data();
        view->picture_width = content.picture->width;
        view->picture_height = content.picture->height;
        view->picture_header = content.picture_header;
    }
    const galaxy::render::NativeSettingsGraph& graph = content.graph;
    static_assert(galaxy::ui::kBenchmarkResultsSendable == NEBULA_BENCHMARK_RESULTS_SENDABLE &&
                  galaxy::ui::kBenchmarkResultsSent == NEBULA_BENCHMARK_RESULTS_SENT &&
                  galaxy::ui::kBenchmarkFromResults == NEBULA_BENCHMARK_FROM_RESULTS &&
                  galaxy::ui::kBenchmarkResultsExport == NEBULA_BENCHMARK_RESULTS_EXPORT &&
                  galaxy::ui::kBenchmarkResultsExported == NEBULA_BENCHMARK_RESULTS_EXPORTED);
    using galaxy::ui::benchmark_menu::SendOutcome;
    static_assert(static_cast<int>(SendOutcome::NoConnection) == NEBULA_BENCHMARK_SEND_NO_CONNECTION &&
                  static_cast<int>(SendOutcome::TooMany) == NEBULA_BENCHMARK_SEND_TOO_MANY &&
                  static_cast<int>(SendOutcome::ServerBusy) == NEBULA_BENCHMARK_SEND_SERVER_BUSY &&
                  static_cast<int>(SendOutcome::Refused) == NEBULA_BENCHMARK_SEND_REFUSED &&
                  static_cast<int>(SendOutcome::NotMade) == NEBULA_BENCHMARK_SEND_NOT_MADE);
    if (!graph.mean_ms.empty() && graph.mean_ms.size() == graph.longest_ms.size() && !graph.stage_starts.empty()) {
        view->graph_columns = static_cast<uint32_t>(graph.mean_ms.size());
        view->graph_mean_ms = graph.mean_ms.data();
        view->graph_longest_ms = graph.longest_ms.data();
        view->graph_stage_count = static_cast<uint32_t>(graph.stage_starts.size());
        view->graph_stage_starts = graph.stage_starts.data();
    }
#endif
}

uint32_t svc_benchmark_arrival(void*, const char* stage, int32_t scenario) {
#if defined(NEBULA_HOST_RENDERER)
    return stage != nullptr ? galaxy::bench::take_direct_arrival(stage, scenario) : 0u;
#else
    static_cast<void>(stage);
    static_cast<void>(scenario);
    return 0u;
#endif
}

// The benchmark's run as the game's run panel shows it (benchmark.h live_state).
int32_t svc_benchmark_state(void*, NebulaBenchmarkState* state) {
#if defined(NEBULA_HOST_RENDERER)
    static_assert(static_cast<uint32_t>(galaxy::bench::Part::Yours) == NEBULA_BENCHMARK_PART_YOURS &&
                      static_cast<uint32_t>(galaxy::bench::Part::Probe) == NEBULA_BENCHMARK_PART_PROBE &&
                      static_cast<uint32_t>(galaxy::bench::Part::Again) == NEBULA_BENCHMARK_PART_AGAIN,
                  "the benchmark's parts are numbered alike");
    galaxy::bench::LiveState live;
    if (state == nullptr || !galaxy::bench::live_state(live)) return 0;
    std::memset(state, 0, sizeof(*state));
    state->step = live.step;
    state->steps = live.steps;
    state->part = static_cast<uint32_t>(live.part);
    state->showing = live.showing ? 1u : 0u;
    state->fps_tenths = live.fps_tenths;
    state->progress = live.progress;
    state->stopping = live.stopping ? 1u : 0u;
    state->input = galaxy::render::native_settings_hint_input();
    state->cover = std::min(live.cover, 255u);
    std::snprintf(state->stage, sizeof(state->stage), "%s", live.stage.c_str());
    using galaxy::bench::LiveBucket;
    static_assert(galaxy::bench::kLiveColumns == NEBULA_BENCHMARK_COLUMNS && galaxy::bench::kLiveBuckets == NEBULA_BENCHMARK_BUCKETS &&
                      galaxy::bench::kLiveCpuBuckets == NEBULA_BENCHMARK_CPU_BUCKETS &&
                      static_cast<int>(LiveBucket::GameThread) == NEBULA_BENCHMARK_BUCKET_GAME_THREAD &&
                      static_cast<int>(LiveBucket::RenderThread) == NEBULA_BENCHMARK_BUCKET_RENDER_THREAD &&
                      static_cast<int>(LiveBucket::Audio) == NEBULA_BENCHMARK_BUCKET_AUDIO &&
                      static_cast<int>(LiveBucket::Scene) == NEBULA_BENCHMARK_BUCKET_SCENE &&
                      static_cast<int>(LiveBucket::RayTracing) == NEBULA_BENCHMARK_BUCKET_RAY_TRACING &&
                      static_cast<int>(LiveBucket::Effects) == NEBULA_BENCHMARK_BUCKET_EFFECTS &&
                      static_cast<int>(LiveBucket::Output) == NEBULA_BENCHMARK_BUCKET_OUTPUT,
                  "the panel's line and bars are the host's");
    std::copy(live.times.frame_ms.begin(), live.times.frame_ms.end(), state->frame_ms);
    std::copy(live.times.bucket_ms.begin(), live.times.bucket_ms.end(), state->bucket_ms);
    return 1;
#else
    (void)state;
    return 0;
#endif
}

// The pointer's input to the settings menu: NEBULA_SETTINGS_* are galaxy::render::NativeSettingsInput's values.
void svc_settings_input(void*, uint32_t action, int32_t arg) {
#if defined(NEBULA_HOST_RENDERER)
    if (action == NEBULA_SETTINGS_CLOSE && gSceneBegins.load(std::memory_order_relaxed) == 0u && g_settings_open_views <= 1u) {
        // Before the game's first 3D scene (the boot) the game closes a menu asked for there in the frame it first reads
        // it open, without drawing it: that close answers nothing, and a menu with a question is hidden until the first
        // 3D scene (svc_submit_frame). A close in a later frame is a press on the menu the game shows (its launcher, a
        // question it lets stand in the boot) and answers as Escape.
        galaxy::render::native_settings_input(galaxy::render::NativeSettingsInput::CloseUnseen, arg);
    } else if ((action >= NEBULA_SETTINGS_OPEN && action <= NEBULA_SETTINGS_SET_VALUE) || action == NEBULA_SETTINGS_PICK || action == NEBULA_SETTINGS_GRID) {
        galaxy::render::native_settings_input(static_cast<galaxy::render::NativeSettingsInput>(action), arg);
    }
#else
    (void)action, (void)arg;
#endif
}

// Nebula's screens with small text (sharp_2d): the 2D layer at the window's resolution while they show.
void svc_sharp_2d(void*, uint32_t on) {
#if defined(NEBULA_HOST_RENDERER)
    galaxy::render::request_sharp_2d(on != 0u);
#else
    (void)on;
#endif
}

void svc_movie_frame(void*, const char* name, int32_t frame, float frame_rate, const void* data, uint64_t size,
                     uint32_t width, uint32_t height) {
#if defined(NEBULA_HOST_RENDERER)
    galaxy::render::attach_movie_frame(name, frame, frame_rate, data, size, width, height);
#else
    (void)name, (void)frame, (void)frame_rate, (void)data, (void)size, (void)width, (void)height;
#endif
}

// The picture interval for the game (nebula_game_api.h picture_interval_ns): the render thread's slot clock
// (present_clock.h g_slot_period_qpc); 0 with none, on a host with no display, and in deterministic test mode (the
// game's time is its frames there).
uint64_t svc_picture_interval_ns(void*) {
    if (deterministic_mode()) {
        return 0u;
    }
    const std::int64_t slot = galaxy::render::g_slot_period_qpc.load(std::memory_order_relaxed);
    return slot > 0 ? static_cast<uint64_t>(galaxy::qpc_to_ns(slot)) : 0u;
}

// The game's steady clock: nanoseconds since the process's first read, plus one (0 means "never" to its users).
uint64_t svc_clock_ns(void*) {
    if (deterministic_mode()) {
        return gDeterministicFrames.load(std::memory_order_relaxed) * 1000000000ull / static_cast<uint64_t>(galaxy::kGameStepsPerSecond) + 1u;
    }
    static const Clock::time_point start = Clock::now();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count()) + 1u;
}

int64_t svc_calendar_ns(void*) {
    if (deterministic_mode()) {
        // A fixed date (2026-01-01 from 2000-01-01), then the frames' time.
        constexpr int64_t kFixedDate = 820454400;
        return kFixedDate * 1000000000ll + static_cast<int64_t>(gDeterministicFrames.load(std::memory_order_relaxed)) * galaxy::kGameStepNs;
    }
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
    const std::time_t fields = _mkgmtime(&local);
#else
    localtime_r(&seconds, &local);
    const std::time_t fields = timegm(&local);
#endif
    const int64_t unix_to_2000 = 946684800;
    const int64_t fraction = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count() %
        1000000000;
    return (static_cast<int64_t>(fields) - unix_to_2000) * 1000000000 + fraction;
}

std::atomic<int32_t> gStarPointerMode{-1};

// A mod's action for its keycap (nebula_game_api.h mod_action_keys): on the controller the icons show, the player's
// first binding there, else its default there.
uint32_t svc_mod_action_keys(void*, const char* mod_id, const char* action, char* text, uint32_t capacity) {
#if defined(NEBULA_HOST_RENDERER)
    using galaxy::input::ButtonIconStyle;
    using galaxy::input::ControlScheme;
    if (mod_id == nullptr || action == nullptr || text == nullptr || capacity == 0u) return 0u;
    const galaxy::input::ButtonIconSpec spec = galaxy::host::button_icons(false);
    const ControlScheme scheme = spec.style == ButtonIconStyle::Keyboard      ? ControlScheme::Keyboard
                                 : spec.style == ButtonIconStyle::Nintendo    ? ControlScheme::SwitchPro
                                 : spec.style == ButtonIconStyle::PlayStation ? ControlScheme::PlayStation
                                                                              : ControlScheme::Xbox;
    // No mod named (ui 1.5's "pad:<input>" keys): the player's binding of that game input, a keyboard's when the
    // controller has none.
    if (mod_id[0] == '\0') {
        const auto target = galaxy::input::parse_game_input(action);
        if (!target) return 0u;
        const galaxy::input::ControlsConfig controls = galaxy::input::get_controls_config();
        const auto first_on = [&](ControlScheme on) {
            for (const galaxy::input::InputSource& source : controls.table(on)[*target]) {
                if (!source.empty()) return galaxy::input::format_input_source(on, source);
            }
            return std::string();
        };
        std::string bound = first_on(scheme);
        if (bound.empty()) bound = first_on(ControlScheme::Keyboard);
        if (bound.starts_with("Position.")) bound.erase(0u, 9u);
        if (bound.empty() || bound.size() + 1u > capacity) return 0u;
        std::memcpy(text, bound.c_str(), bound.size() + 1u);
        return static_cast<uint32_t>(bound.size());
    }
    // As the controller in use has it; with nothing there, its keyboard key, never its option's id (MODQA-023).
    const std::string shown = galaxy::input::mod_actions::shown_keys(scheme, mod_id, action);
    if (shown.empty() || shown.size() + 1u > capacity) return 0u;
    std::memcpy(text, shown.c_str(), shown.size() + 1u);
    return static_cast<uint32_t>(shown.size());
#else
    (void)mod_id;
    (void)action;
    (void)text;
    (void)capacity;
#endif
    return 0u;
}

void svc_button_icons(void*, NebulaButtonIcons* icons) {
    *icons = NebulaButtonIcons{};
#if defined(NEBULA_HOST_RENDERER)
    static_assert(galaxy::input::kButtonIconCount == NEBULA_BUTTON_ICONS &&
                  static_cast<int>(galaxy::input::ButtonIconStyle::Keyboard) == NEBULA_ICON_STYLE_KEYBOARD &&
                  static_cast<int>(galaxy::input::ButtonGlyph::Key) == NEBULA_ICON_KEY &&
                  static_cast<int>(galaxy::input::ButtonGlyph::StickAxis) == NEBULA_ICON_STICK_AXIS &&
                  static_cast<int>(galaxy::input::ButtonIconModel::GameCube) == NEBULA_ICON_MODEL_GAMECUBE &&
                  static_cast<int>(galaxy::input::ButtonIconModel::Steam) == NEBULA_ICON_MODEL_STEAM &&
                  static_cast<int>(galaxy::input::ButtonIconModel::DualSenseEdge) == NEBULA_ICON_MODEL_DUALSENSE_EDGE &&
                  galaxy::input::kKeyIconLayoutFirst == NEBULA_KEY_LAYOUT_FIRST &&
                  galaxy::input::kKeyIconLayoutCount == NEBULA_KEY_LAYOUT_KEYS &&
                  galaxy::input::kKeyIconMouseLeft == NEBULA_KEY_MOUSE_LEFT &&
                  galaxy::input::kKeyIconOther == NEBULA_KEY_OTHER && galaxy::input::kKeyIconCount == NEBULA_KEYS &&
                  NEBULA_KEY_SPACE == 75 && NEBULA_KEY_RIGHT_WIN == 106 && NEBULA_KEYS < galaxy::input::kKeyIconNone);
    const int32_t mode = gStarPointerMode.load(std::memory_order_relaxed);
    const bool menu = mode >= 0 && static_cast<uint32_t>(mode) < galaxy::input::kStarPointerModeCount &&
                      galaxy::input::play_context_from_star_pointer_mode(static_cast<uint32_t>(mode)) !=
                          galaxy::input::PlayContext::Play;
    const galaxy::input::ButtonIconSpec spec = galaxy::host::button_icons(menu);
    icons->style = static_cast<uint8_t>(spec.style);
    icons->model = static_cast<uint8_t>(spec.model);
    for (size_t i = 0; i < NEBULA_BUTTON_ICONS; ++i) {
        icons->glyphs[i] = static_cast<uint8_t>(spec.glyphs[i]);
        icons->places[i] = spec.places[i];
    }
    for (size_t i = 0; i < 4u; ++i) icons->pad_keys[i] = spec.pad_keys[i];
    for (size_t i = 0; i < NEBULA_KEY_LAYOUT_KEYS; ++i) icons->layout[i] = spec.layout[i];
    for (size_t i = 0; i < NEBULA_BUTTON_ICONS; ++i) {
        std::memcpy(icons->other[i], spec.other[i].data(), NEBULA_KEY_NAME_CHARS);
        icons->other[i][NEBULA_KEY_NAME_CHARS - 1] = '\0';
    }
    icons->spin_glyph = static_cast<uint8_t>(spec.spin_glyph);
    icons->spin_place = spec.spin_place;
#endif
    // The game's pictures of the Wii Remote's gestures (how to shake it to spin, tilt it to steer) show where they teach
    // what the player does (A3.4): a real remote in hand, or a controller (or a phone) that makes the gesture by its own
    // motion. A controller that spins by a button and steers by its stick is shown none.
    bool gesture_pictures = false;
#if defined(NEBULA_HOST_RENDERER)
    gesture_pictures = galaxy::host::g_gestures_by_motion.load(std::memory_order_relaxed);
#endif
#if defined(NEBULA_REAL_WIIMOTE)
    gesture_pictures = gesture_pictures || galaxy::host::real_wiimote_in_use();
#endif
    icons->wii_remote = gesture_pictures ? 1u : 0u;
}

// The scale the renderer last drew the 2D layer at (render_core: the scene target in use when the scene ends).
uint32_t svc_layer_2d_lines(void*) {
#if defined(NEBULA_HOST_RENDERER)
    return galaxy::render::layer_2d_lines();
#else
    return 0u;
#endif
}

// The game asks while it could pause: 1 once per request.
int svc_take_pause_request(void*) {
    return gPauseRequest.exchange(false, std::memory_order_acq_rel) ? 1 : 0;
}

#if defined(NEBULA_HOST_RENDERER)
// The settings' galaxy select: its galaxies for the game to name, and the names it gives.
int svc_galaxy_select_stage(void*, uint32_t index, char* id, uint32_t capacity, uint32_t* stars) {
    if (index >= galaxy::render::kGalaxyStageCount || id == nullptr || capacity == 0u) {
        return 0;
    }
    std::snprintf(id, capacity, "%s", galaxy::render::kGalaxyStages[index].id);
    if (stars != nullptr) *stars = galaxy::render::kGalaxyStages[index].stars;
    return 1;
}

int svc_galaxy_select_names_wanted(void*) {
    return galaxy::render::take_galaxy_select_names_wanted() ? 1 : 0;
}

void svc_galaxy_select_name(void*, uint32_t index, uint32_t star, const uint16_t* name) {
    galaxy::render::set_galaxy_select_name(index, star, message_utf8(name));
}
#else
int svc_galaxy_select_stage(void*, uint32_t, char*, uint32_t, uint32_t*) { return 0; }
int svc_galaxy_select_names_wanted(void*) { return 0; }
void svc_galaxy_select_name(void*, uint32_t, uint32_t, const uint16_t*) {}
#endif

// The calling thread's load costs (load_cost): registration time is counted only under --diagnostics scene-loads.
thread_local NebulaLoadCost tLoadCost{};

class RegisterSpan {
public:
    RegisterSpan() : start_(::galaxy::diagnosing(::galaxy::kDiagnoseSceneLoads) ? Clock::now() : Clock::time_point{}) {}
    ~RegisterSpan() {
        if (start_ == Clock::time_point{}) {
            return;
        }
        tLoadCost.register_ns += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start_).count());
        ++tLoadCost.registers;
    }
    RegisterSpan(const RegisterSpan&) = delete;
    RegisterSpan& operator=(const RegisterSpan&) = delete;

private:
    Clock::time_point start_;
};

void svc_load_cost(void*, NebulaLoadCost* cost) {
    *cost = tLoadCost;
#if defined(NEBULA_HOST_RENDERER)
    cost->convert_ns = galaxy::render::texture_convert_ns();
#endif
#if defined(__linux__)
    // Linux and Android count a thread's major faults (pages read from the drive); the other systems count them per
    // process only, or with the soft faults mixed in.
    rusage usage{};
    if (getrusage(RUSAGE_THREAD, &usage) == 0) {
        cost->page_reads = static_cast<uint64_t>(usage.ru_majflt);
    }
#endif
}

// What the game draws from, registered once. A service reads what it is given before it returns.
#if defined(NEBULA_HOST_RENDERER)
uint32_t svc_model_register(void*, const void* file, uint32_t* first_mesh) {
    const RegisterSpan span;
    return galaxy::render::registries().model_register(file, first_mesh);
}
void svc_model_free(void*, uint32_t model) {
    galaxy::render::registries().model_free(model);
}
uint32_t svc_mesh_register(void*, const NebulaFrameMesh* mesh) {
    const RegisterSpan span;
    return galaxy::render::registries().mesh_register(*mesh);
}
void svc_mesh_free(void*, uint32_t mesh) {
    galaxy::render::registries().mesh_free(mesh);
}
uint32_t svc_texture_register(void*, const NebulaTextureImage* image) {
    const RegisterSpan span;
    const uint32_t texture = galaxy::render::textures().register_image(*image);
    galaxy::render::registries().note_picture(texture, *image);
    return texture;
}
void svc_texture_update(void*, uint32_t texture, const void* bytes, uint32_t size) {
    galaxy::render::textures().update_image(texture, bytes, size);
}
void svc_texture_free(void*, uint32_t texture) {
    galaxy::render::registries().forget_picture(texture);
    galaxy::render::textures().free_image(texture);
}
uint32_t svc_texture_target(void*) {
    return galaxy::render::textures().new_target();
}
uint32_t svc_texture_table(void*, const NebulaFrameTexture* list, uint32_t count) {
    return galaxy::render::registries().texture_table(list, count);
}
uint32_t svc_material_register(void*, const float (*rows)[4], uint32_t vertex_rows, uint32_t pixel_rows) {
    return galaxy::render::registries().material_register(rows, vertex_rows, pixel_rows);
}
uint32_t svc_material_form_register(void*, const float (*rows)[4], const NebulaModelRowSource* sources, uint32_t vertex_rows,
                                    uint32_t pixel_rows) {
    return galaxy::render::registries().material_form_register(rows, sources, vertex_rows, pixel_rows);
}
uint32_t svc_pipeline_register(void*, const NebulaPipelineDesc* desc, const NebulaLayoutInput* inputs) {
    return galaxy::render::registries().pipeline_register(*desc, inputs);
}
void svc_submit_frame(void*, NebulaFrameList* list) {
    if ((list->flags & NEBULA_FRAME_HAS_SCENE) != 0u) {
        // The first 3D scene (the title's, or a test's galaxy) is where the game first shows a menu: one the boot's
        // close hid with a question standing opens again (svc_settings_input). An extension preparing the game unseen
        // (a test's setup, which needs the scene and its sequences going) holds it until it is done.
        gSceneBegins.fetch_add(1, std::memory_order_relaxed);
        if (!galaxy::extensions::holds_menus()) galaxy::render::native_settings_reopen_held();
        galaxy::render::g_start_over.store(true, std::memory_order_relaxed);
        end_boot_fast("first 3D scene");
        if (!gStartDone) note_start_done();
    }
    list->game_frame = gGameFrames.load(std::memory_order_relaxed);
    // The ray-tracing record as this list's step left it, for the renderer to light this list by (rt_game_bridge.h).
    galaxy::rt_game_capture(list->game_frame);
    galaxy::render::attach_frame_list(list);
    // Its picture is shown when the frame clock shows the game's picture and the start does not skip frames: with
    // in-between pictures its sequence then starts as it arrives (I-004), not at the present the next frame asks for,
    // which then only supersedes it when it is black (a restart: the last list before black can show for a step).
    const bool shows = gFrameShowsPicture.load(std::memory_order_relaxed) && !gBootFast.load(std::memory_order_relaxed);
    submit_frame(false, false, shows);
}
// draw.post (docs/modding/reference/services/draw.md): the program compiled for the running renderer (mod_post.cpp).
static_assert(int{galaxy::render::kModPostOk} == NEBULA_POST_OK && int{galaxy::render::kModPostCompile} == NEBULA_POST_COMPILE &&
                  int{galaxy::render::kModPostNoMotion} == NEBULA_POST_NO_MOTION,
              "post_register's results are the game's");
int32_t svc_post_register(void*, const void* text, uint32_t size, uint32_t reads, uint32_t* program, char* error,
                          uint32_t error_capacity) {
    return galaxy::render::mod_post_register(text, size, reads, program, error, error_capacity);
}
void svc_post_free(void*, uint32_t program) {
    galaxy::render::mod_post_free(program);
}

// draw.view 1.4: what a mod's large views may still take (nebula_game_api.h video_free_bytes).
uint64_t svc_video_free_bytes(void*) {
    std::uint64_t usage = 0;
    std::uint64_t budget = 0;
    if (!galaxy::render::video_memory(usage, budget)) return UINT64_MAX;
    if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) budget = asked;
    return budget > usage ? budget - usage : 0u;
}
// svc.xr (galaxy/render/xr_bridge.h).
int32_t svc_xr_present(void*) {
    return galaxy::xr::present() ? 1 : 0;
}
int32_t svc_xr_start(void*) {
    return galaxy::xr::start();
}
void svc_xr_stop(void*) {
    galaxy::xr::stop();
}
int32_t svc_xr_sample(void*, NebulaXrSample* sample) {
    return galaxy::xr::sample(*sample) ? 1 : 0;
}
void svc_xr_haptic(void*, uint32_t hand, float amplitude, float seconds) {
    galaxy::xr::haptic(hand, amplitude, seconds);
}
// svc.display (galaxy/render/display_outputs.h). The system's side of it is made at the first call: a game whose mods ask
// for no display has none of it.
galaxy::display::Manager& display_outputs() {
    static const bool made = [] {
        galaxy::display::outputs().set_wake(&galaxy::render::wake_displays);
        galaxy::display::outputs().set_backend(galaxy::display::system_backend(), true);
        return true;
    }();
    (void)made;
    return galaxy::display::outputs();
}
uint32_t svc_output_screens(void*, NebulaOutputScreen* out, uint32_t capacity) {
    return display_outputs().screens(out, capacity);
}
int32_t svc_output_open(void*, const NebulaOutputDesc* desc) {
    return display_outputs().open(*desc);
}
void svc_output_close(void*, uint32_t output) {
    display_outputs().close(output);
}
int32_t svc_output_state(void*, uint32_t output, NebulaOutputState* out) {
    return display_outputs().state(output, *out) ? 1 : 0;
}
int32_t svc_output_change(void*, uint32_t output, const NebulaOutputDesc* desc) {
    return display_outputs().change(output, *desc) ? 1 : 0;
}
int32_t svc_output_event(void*, NebulaOutputEvent* out) {
    return display_outputs().take_event(*out) ? 1 : 0;
}
void svc_output_submit(void*, uint32_t output, const NebulaOutputPicture* picture, NebulaFrameList* list) {
    list->game_frame = gGameFrames.load(std::memory_order_relaxed);
    galaxy::render::submit_display(output, *picture, list);
}
#else
// With no renderer nothing is drawn: every id is 0 and a list is read by nobody.
uint32_t svc_model_register(void*, const void*, uint32_t* first_mesh) {
    *first_mesh = 0u;
    return 0u;
}
void svc_model_free(void*, uint32_t) {}
uint32_t svc_mesh_register(void*, const NebulaFrameMesh*) {
    return 0u;
}
void svc_mesh_free(void*, uint32_t) {}
uint32_t svc_texture_register(void*, const NebulaTextureImage*) {
    return 0u;
}
void svc_texture_update(void*, uint32_t, const void*, uint32_t) {}
void svc_texture_free(void*, uint32_t) {}
uint32_t svc_texture_target(void*) {
    return 0u;
}
uint32_t svc_texture_table(void*, const NebulaFrameTexture*, uint32_t) {
    return 0u;
}
uint32_t svc_material_register(void*, const float (*)[4], uint32_t, uint32_t) {
    return 0u;
}
uint32_t svc_material_form_register(void*, const float (*)[4], const NebulaModelRowSource*, uint32_t, uint32_t) {
    return 0u;
}
uint32_t svc_pipeline_register(void*, const NebulaPipelineDesc*, const NebulaLayoutInput*) {
    return 0u;
}
void svc_submit_frame(void*, NebulaFrameList* list) {
    if ((list->flags & NEBULA_FRAME_HAS_SCENE) != 0u) {
        gSceneBegins.fetch_add(1, std::memory_order_relaxed);
        end_boot_fast("first 3D scene");
        if (!gStartDone) note_start_done();
    }
    nebula_frame_list_release(list);
}
int32_t svc_post_register(void*, const void*, uint32_t, uint32_t, uint32_t* program, char* error, uint32_t error_capacity) {
    if (program != nullptr) {
        *program = 0u;
    }
    if (error != nullptr && error_capacity != 0u) {
        std::snprintf(error, error_capacity, "%s", "no renderer: nothing is drawn");
    }
    return NEBULA_POST_COMPILE;
}
void svc_post_free(void*, uint32_t) {}
uint64_t svc_video_free_bytes(void*) { return UINT64_MAX; }
// svc.xr: with no renderer there is no picture for a headset.
int32_t svc_xr_present(void*) {
    return 0;
}
int32_t svc_xr_start(void*) {
    return -1;
}
void svc_xr_stop(void*) {}
int32_t svc_xr_sample(void*, NebulaXrSample* sample) {
    *sample = NebulaXrSample{};
    return 0;
}
void svc_xr_haptic(void*, uint32_t, float, float) {}
// svc.display: with no renderer no window has a picture.
uint32_t svc_output_screens(void*, NebulaOutputScreen*, uint32_t) { return 0u; }
int32_t svc_output_open(void*, const NebulaOutputDesc*) { return NEBULA_OUTPUT_NO_WINDOWS; }
void svc_output_close(void*, uint32_t) {}
int32_t svc_output_state(void*, uint32_t, NebulaOutputState*) { return 0; }
int32_t svc_output_change(void*, uint32_t, const NebulaOutputDesc*) { return 0; }
int32_t svc_output_event(void*, NebulaOutputEvent*) { return 0; }
void svc_output_submit(void*, uint32_t, const NebulaOutputPicture*, NebulaFrameList* list) { nebula_frame_list_release(list); }
#endif

// The Mii library's file (mii_import.h) in the data folder; a Wii save folder's Mii database (or an earlier Nebula's)
// is where it starts the first time. The game reads its Miis by place as typed records.
fs::path mii_library_path() {
    return gSaveRoot / "nebula-miis.txt";
}
fs::path console_mii_database_path() {
    return gSaveRoot / fs::path(galaxy::host::wii_mii_database_member());
}

NebulaMii nebula_mii(const galaxy::host::MiiFields& f) {
    NebulaMii m{};
    m.sex = f.sex;
    m.birth_month = f.birth_month;
    m.birth_day = f.birth_day;
    m.favorite_color = f.favorite_color;
    m.favorite = f.favorite;
    m.local_only = f.local_only;
    m.height = f.height;
    m.build = f.build;
    m.face_type = f.face_type;
    m.face_color = f.face_color;
    m.face_texture = f.face_texture;
    m.hair_type = f.hair_type;
    m.hair_color = f.hair_color;
    m.hair_flip = f.hair_flip;
    m.eye_type = f.eye_type;
    m.eye_color = f.eye_color;
    m.eye_scale = f.eye_scale;
    m.eye_rotate = f.eye_rotate;
    m.eye_x = f.eye_x;
    m.eye_y = f.eye_y;
    m.eyebrow_type = f.eyebrow_type;
    m.eyebrow_color = f.eyebrow_color;
    m.eyebrow_scale = f.eyebrow_scale;
    m.eyebrow_rotate = f.eyebrow_rotate;
    m.eyebrow_x = f.eyebrow_x;
    m.eyebrow_y = f.eyebrow_y;
    m.nose_type = f.nose_type;
    m.nose_scale = f.nose_scale;
    m.nose_y = f.nose_y;
    m.mouth_type = f.mouth_type;
    m.mouth_color = f.mouth_color;
    m.mouth_scale = f.mouth_scale;
    m.mouth_y = f.mouth_y;
    m.mustache = f.mustache;
    m.beard_type = f.beard_type;
    m.beard_color = f.beard_color;
    m.beard_scale = f.beard_scale;
    m.beard_y = f.beard_y;
    m.glass_type = f.glass_type;
    m.glass_color = f.glass_color;
    m.glass_scale = f.glass_scale;
    m.glass_y = f.glass_y;
    m.mole_type = f.mole_type;
    m.mole_scale = f.mole_scale;
    m.mole_x = f.mole_x;
    m.mole_y = f.mole_y;
    std::copy(f.name.begin(), f.name.end(), m.name);
    std::copy(f.creator.begin(), f.creator.end(), m.creator);
    std::copy(f.create_id.begin(), f.create_id.end(), m.create_id);
    return m;
}

uint32_t svc_mii_count(void*) {
    return galaxy::host::mii_library_count();
}

void svc_mii_decode(void*, const uint8_t* bytes, NebulaMii* mii) {
    galaxy::host::MiiRecord record{};
    std::memcpy(record.data(), bytes, record.size());
    galaxy::host::fix_wii_mii(record);
    *mii = nebula_mii(galaxy::host::decode_wii_mii(record));
}

void svc_mii_encode(void*, const NebulaMii* m, uint8_t* bytes) {
    galaxy::host::MiiFields f{};
#define NEBULA_MII_FIELD(name) f.name = m->name;
    NEBULA_MII_FIELD(sex) NEBULA_MII_FIELD(birth_month) NEBULA_MII_FIELD(birth_day) NEBULA_MII_FIELD(favorite_color)
    NEBULA_MII_FIELD(favorite) NEBULA_MII_FIELD(local_only) NEBULA_MII_FIELD(height) NEBULA_MII_FIELD(build)
    NEBULA_MII_FIELD(face_type) NEBULA_MII_FIELD(face_color) NEBULA_MII_FIELD(face_texture) NEBULA_MII_FIELD(hair_type)
    NEBULA_MII_FIELD(hair_color) NEBULA_MII_FIELD(hair_flip) NEBULA_MII_FIELD(eye_type) NEBULA_MII_FIELD(eye_color)
    NEBULA_MII_FIELD(eye_scale) NEBULA_MII_FIELD(eye_rotate) NEBULA_MII_FIELD(eye_x) NEBULA_MII_FIELD(eye_y)
    NEBULA_MII_FIELD(eyebrow_type) NEBULA_MII_FIELD(eyebrow_color) NEBULA_MII_FIELD(eyebrow_scale)
    NEBULA_MII_FIELD(eyebrow_rotate) NEBULA_MII_FIELD(eyebrow_x) NEBULA_MII_FIELD(eyebrow_y) NEBULA_MII_FIELD(nose_type)
    NEBULA_MII_FIELD(nose_scale) NEBULA_MII_FIELD(nose_y) NEBULA_MII_FIELD(mouth_type) NEBULA_MII_FIELD(mouth_color)
    NEBULA_MII_FIELD(mouth_scale) NEBULA_MII_FIELD(mouth_y) NEBULA_MII_FIELD(mustache) NEBULA_MII_FIELD(beard_type)
    NEBULA_MII_FIELD(beard_color) NEBULA_MII_FIELD(beard_scale) NEBULA_MII_FIELD(beard_y) NEBULA_MII_FIELD(glass_type)
    NEBULA_MII_FIELD(glass_color) NEBULA_MII_FIELD(glass_scale) NEBULA_MII_FIELD(glass_y) NEBULA_MII_FIELD(mole_type)
    NEBULA_MII_FIELD(mole_scale) NEBULA_MII_FIELD(mole_x) NEBULA_MII_FIELD(mole_y)
#undef NEBULA_MII_FIELD
    std::copy(std::begin(m->name), std::end(m->name), std::begin(f.name));
    std::copy(std::begin(m->creator), std::end(m->creator), std::begin(f.creator));
    std::copy(std::begin(m->create_id), std::end(m->create_id), std::begin(f.create_id));
    const galaxy::host::MiiRecord record = galaxy::host::encode_wii_mii(f);
    std::memcpy(bytes, record.data(), record.size());
}

int32_t svc_mii_record(void*, uint32_t place, NebulaMii* mii) {
    const std::optional<galaxy::host::MiiFields> fields = galaxy::host::mii_library_mii(place);
    if (!fields) {
        return 0;
    }
    if (mii != nullptr) {
        *mii = nebula_mii(*fields);
    }
    return 1;
}

// The wheel's turn the window gathered since the game last asked.
int32_t svc_pointer_wheel(void*) {
#if defined(NEBULA_HOST_RENDERER)
    return galaxy::render::take_pointer_wheel();
#else
    return 0;
#endif
}

// The finger on a touch screen for Nebula's menus (host_input.h menu_finger).
int32_t svc_menu_finger(void*, NebulaMenuFinger* finger) {
#if defined(NEBULA_HOST_RENDERER)
    galaxy::host::MenuFinger now;
    if (finger == nullptr || !galaxy::host::menu_finger(now)) {
        return 0;
    }
    *finger = {now.touch, now.down ? 1u : 0u, now.moved ? 1u : 0u, now.x, now.y, now.land_x, now.land_y, now.vx, now.vy};
    return 1;
#else
    (void)finger;
    return 0;
#endif
}

std::atomic<uint32_t> gTiltSection{0};
std::atomic<uint8_t> gMotor{0};
std::atomic<uint8_t> gMotor2{0};  // player 2's (co-star mode)

// The game's thread only: the pointer mode the controls follow, held while a closed wipe covers the screen.
galaxy::input::CoveredModeHold gModeHold;

void follow_star_pointer_mode(int32_t mode) {
    char text[64];
    if (gStarPointerMode.exchange(mode, std::memory_order_relaxed) != mode) {
#if defined(NEBULA_HOST_RENDERER)
        // A menu opens (the pause menu among them): play stands still, a good time for a phone to write its cache.
        if (mode >= 0 && static_cast<uint32_t>(mode) < galaxy::input::kStarPointerModeCount &&
            galaxy::input::play_context_from_star_pointer_mode(static_cast<uint32_t>(mode)) != galaxy::input::PlayContext::Play) {
            galaxy::render::request_pipeline_save();
        }
#endif
        std::snprintf(text, sizeof(text), "star pointer mode %d", static_cast<int>(mode));
        log_line("context:", text);
    }
}

void svc_game_context(void*, uint32_t what, int32_t value) {
    char text[64];
    if (what == NEBULA_CONTEXT_STAR_POINTER_MODE) {
        const bool was_holding = gModeHold.holding();
        follow_star_pointer_mode(gModeHold.game(value));
        if (gModeHold.holding() && !was_holding) {
            std::snprintf(text, sizeof(text), "star pointer mode %d held under the wipe", static_cast<int>(value));
            log_line("context:", text);
        }
    } else if (what == NEBULA_CONTEXT_DEV_TEXT_READ) {
        galaxy::mods::text_reload_served(static_cast<std::uint32_t>(value));
    } else if (what == NEBULA_CONTEXT_SCREEN_COVERED) {
        follow_star_pointer_mode(gModeHold.covered(value != 0));
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::g_screen_covered.store(value != 0 ? 1 : 0, std::memory_order_relaxed);
#endif
    } else if (what == NEBULA_CONTEXT_TILT_SECTION) {
        if (gTiltSection.exchange(static_cast<uint32_t>(value), std::memory_order_relaxed) != static_cast<uint32_t>(value)) {
            std::snprintf(text, sizeof(text), "tilt section %d", static_cast<int>(value));
            log_line("context:", text);
        }
    } else if (what == NEBULA_CONTEXT_FRAME_GENERATION) {
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::note_frame_generation_allowed(value != 0);
#endif
    } else if (what == NEBULA_CONTEXT_TOUCH_TARGET) {
#if defined(NEBULA_HOST_RENDERER)
        galaxy::host::note_touch_target(static_cast<std::uint32_t>(value));
#endif
    } else if (what == NEBULA_CONTEXT_CORNER_BUTTONS) {
#if defined(NEBULA_HOST_RENDERER)
        galaxy::host::note_corner_buttons(static_cast<std::uint32_t>(value));
#endif
    } else if (what == NEBULA_CONTEXT_SCENE_PLAY) {
#if defined(NEBULA_HOST_RENDERER)
        galaxy::bench::note_play(value != 0);
#endif
    } else if (what == NEBULA_CONTEXT_SCENE_LOADING) {
#if defined(NEBULA_HOST_RENDERER)
        galaxy::render::g_scene_loading.store(value != 0 ? 1 : 0, std::memory_order_relaxed);
#endif
    }
}

const galaxy::assets::AssetStore& asset_table() {
    return gPak.store;
}

#if defined(NEBULA_HOST_RENDERER)
// Ray tracing's table of each stage's numbers in the pak (nebula-import cook/rt_data.rs, with the mods' rows), read once
// before the renderer starts; a pak without it leaves every stage the defaults.
// So are its table of the particle effects that are lights and its section of surfaces and suns.
void load_rt_stage_table() {
    const auto read = [](const char* path) {
        std::string text;
        const std::optional<galaxy::assets::Entry> entry = asset_table().find(path);
        if (entry && !entry->folder) {
            text.resize(static_cast<std::size_t>(entry->length));
            if (!gPak.store.read(entry->position, text.size(), text.data())) {
                text.clear();
            }
        }
        return text;
    };
    galaxy::render::rt::set_rt_stage_table(read(galaxy::render::rt::kRtStagesPath));
    galaxy::render::rt::set_rt_effect_table(read(galaxy::render::rt::kRtEffectsPath));
    galaxy::render::rt::set_rt_surfaces(read(galaxy::render::rt::kRtSurfacesPath));
    // The stages' water paks (cook/fluid_embed.rs), read when the game names a stage (render/rt/rt_fluid_stage.h).
    galaxy::render::rt::set_rt_pak_reader([](std::string_view path, std::vector<std::byte>& out) {
        const std::optional<galaxy::assets::Entry> entry = asset_table().find(path);
        if (!entry || entry->folder) {
            return false;
        }
        out.resize(static_cast<std::size_t>(entry->length));
        return gPak.store.read(entry->position, out.size(), out.data());
    });
}
#endif

int asset_entry_out(const std::optional<galaxy::assets::Entry>& entry, NebulaAssetEntry* out) {
    if (!entry) {
        return 0;
    }
    *out = {};
    out->index = entry->index;
    out->length = static_cast<uint32_t>(entry->length);
    out->position = entry->position;
    out->children = entry->children;
    out->folder = entry->folder ? 1 : 0;
    out->kind = entry->kind;
    out->name = entry->name;
    return 1;
}

// A file a mod provides (assets 1.1, luma_assets_service.h) comes before the store's at its path; its index, above
// every store's, leads entry, child, map and read to it.
int svc_asset_find(void*, const char* path, NebulaAssetEntry* out) {
    if (path == nullptr) {
        return 0;
    }
    if (std::optional<galaxy::assets::Entry> provided = galaxy::luma_assets::provided_find(path)) {
        return asset_entry_out(provided, out);
    }
    return asset_entry_out(asset_table().find(path), out);
}

int svc_asset_find_game(void*, const char* path, NebulaAssetEntry* out) {
    return path != nullptr ? asset_entry_out(asset_table().find_game(path), out) : 0;
}

int svc_asset_entry(void*, int32_t index, NebulaAssetEntry* out) {
    return asset_entry_out(galaxy::luma_assets::is_provided(index) ? galaxy::luma_assets::provided_entry(index)
                                                                   : asset_table().entry(index),
                           out);
}

int svc_asset_added_child(void*, const char* path, uint32_t child, NebulaAssetEntry* out) {
    // What a mod provides at the path replaces the game's whole: nothing is added to it.
    if (path == nullptr || galaxy::luma_assets::provided_find(path)) {
        return 0;
    }
    return asset_entry_out(asset_table().added_child(path, child), out);
}

int svc_asset_child(void*, int32_t folder, uint32_t child, NebulaAssetEntry* out) {
    return asset_entry_out(galaxy::luma_assets::is_provided(folder) ? galaxy::luma_assets::provided_child(folder, child)
                                                                    : asset_table().child(folder, child),
                           out);
}

// The memory all save states together may take (nebula_state_budget.h), or what a test asks for.
uint64_t svc_state_budget(void*) {
    if (const uint64_t asked = galaxy::extensions::state_budget_bytes(); asked != 0u) {
        return asked;
    }
    uint64_t memory = 0;
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    memory = GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0u;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page = sysconf(_SC_PAGESIZE);
    memory = pages > 0 && page > 0 ? static_cast<uint64_t>(pages) * static_cast<uint64_t>(page) : 0u;
#endif
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
    return nebula_state_budget(memory, 1);
#else
    return nebula_state_budget(memory, 0);
#endif
}

// The game's memory. An arena is reserved from the top of the address space down, far above 4 GB and the file views, so an
// address squeezed through 32 bits fails at once, in every run.
void* svc_memory_reserve(void*, uint64_t size) {
#if defined(_WIN32)
    return VirtualAlloc(nullptr, static_cast<SIZE_T>(size), MEM_RESERVE | MEM_TOP_DOWN, PAGE_NOACCESS);
#else
    void* const block = mmap(nullptr, static_cast<size_t>(size), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return block != MAP_FAILED ? block : nullptr;
#endif
}

int svc_memory_commit(void*, void* start, uint64_t size) {
#if defined(_WIN32)
    return VirtualAlloc(start, static_cast<SIZE_T>(size), MEM_COMMIT, PAGE_READWRITE) != nullptr ? 1 : 0;
#else
    (void)start, (void)size;
    return 1;
#endif
}

void svc_memory_decommit(void*, void* start, uint64_t size) {
#if defined(_WIN32)
    VirtualFree(start, static_cast<SIZE_T>(size), MEM_DECOMMIT);
#else
    madvise(start, static_cast<size_t>(size), MADV_DONTNEED);
#endif
}

void svc_memory_release(void*, void* start, uint64_t size) {
#if defined(_WIN32)
    (void)size;
    VirtualFree(start, 0, MEM_RELEASE);
#else
    munmap(start, static_cast<size_t>(size));
#endif
}

// An extension's slow drive (disc_read_delay_us): each way to the store takes this long, so waits on loads are exercised.
void test_drive_delay() {
    const uint32_t delay_us = galaxy::extensions::disc_read_delay_us();
    if (delay_us != 0) {
        std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
    }
}

// --diagnostics file-reads (N-1083): the pages the calling thread read from the drive since its last [read] line (Linux
// and Android count a thread's major faults; 0 elsewhere), so the pages a step waits for are named by the file it
// read or mapped before them.
unsigned long long thread_page_reads_since_last() {
#if defined(__linux__)
    thread_local unsigned long long last = 0;
    rusage usage{};
    if (getrusage(RUSAGE_THREAD, &usage) != 0) {
        return 0;
    }
    const auto now = static_cast<unsigned long long>(usage.ru_majflt);
    const unsigned long long since = now - last;
    last = now;
    return since;
#else
    return 0;
#endif
}

const void* svc_asset_map(void*, int32_t file) {
    test_drive_delay();
    if (galaxy::luma_assets::is_provided(file)) {
        return galaxy::luma_assets::provided_view(file);
    }
    const std::optional<galaxy::assets::Entry> entry = asset_table().entry(file);
    if (!entry) {
        return nullptr;
    }
    if (::galaxy::diagnosing(::galaxy::kDiagnoseFileReads)) {
        const auto cold = gPak.store.residency(entry->position, static_cast<std::size_t>(entry->length));
        std::fprintf(stderr, "[read] frame %llu entry %d mapped size %llu %s shared, cold %zu of %zu pages, thread page reads before %llu\n",
                     static_cast<unsigned long long>(gDeterministicFrames.load()), file,
                     static_cast<unsigned long long>(entry->length), entry->name != nullptr ? entry->name : "?", cold.cold,
                     cold.pages, thread_page_reads_since_last());
    }
    return gPak.store.map(entry->position, static_cast<std::size_t>(entry->length));
}

// The files the game will load soon (asset_read_ahead, G10.13), read into the system's file cache on a thread of their
// own, in the order asked: the game's thread only queues them. The thread starts with the first file and waits for the
// next one for the process's life (a start-again's hand-over stops it with every other thread).
class ReadAhead {
public:
    void ask(std::uint64_t position, std::uint64_t length) {
        {
            const std::lock_guard guard(lock_);
            asked_.push_back({position, length});
            if (!started_) {
                started_ = true;
                std::thread([this] { run(); }).detach();
            }
        }
        wake_.notify_one();
    }

private:
    struct Range {
        std::uint64_t position;
        std::uint64_t length;
    };
    void run() {
        for (;;) {
            Range range{};
            {
                std::unique_lock guard(lock_);
                wake_.wait(guard, [this] { return !asked_.empty(); });
                range = asked_.front();
                asked_.pop_front();
            }
            gPak.store.read_ahead(range.position, static_cast<std::size_t>(range.length));
        }
    }
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<Range> asked_;
    bool started_ = false;
};
ReadAhead& read_ahead_thread() {
    static ReadAhead* const thread = new ReadAhead();  // never freed: the thread may wait in it at the process's end
    return *thread;
}

void svc_asset_read_ahead(void*, int32_t file) {
    if (galaxy::luma_assets::is_provided(file)) {
        return;  // a mod's provided file is no part of the store
    }
    const std::optional<galaxy::assets::Entry> entry = asset_table().entry(file);
    if (!entry || entry->length == 0u) {
        return;
    }
    if (::galaxy::diagnosing(::galaxy::kDiagnoseFileReads)) {
        std::fprintf(stderr, "[read] frame %llu entry %d read ahead size %llu %s\n",
                     static_cast<unsigned long long>(gDeterministicFrames.load(std::memory_order_relaxed)), file,
                     static_cast<unsigned long long>(entry->length), entry->name != nullptr ? entry->name : "?");
    }
    read_ahead_thread().ask(entry->position, entry->length);
}

void* svc_asset_map_private(void*, int32_t file) {
    test_drive_delay();
    // A provided file is no view of the store: the game reads it into its own memory instead (GameAssets::load).
    if (galaxy::luma_assets::is_provided(file)) {
        return nullptr;
    }
    const std::optional<galaxy::assets::Entry> entry = asset_table().entry(file);
    if (!entry) {
        return nullptr;
    }
    const bool trace_reads = ::galaxy::diagnosing(::galaxy::kDiagnoseFileReads);
    const auto cold = trace_reads ? gPak.store.residency(entry->position, static_cast<std::size_t>(entry->length))
                                  : galaxy::assets::AssetStore::Residency{};
    void* const data = gPak.store.map_private(entry->position, static_cast<std::size_t>(entry->length));
    if (trace_reads) {
        std::fprintf(stderr, "[read] frame %llu entry %d mapped size %llu %s at %p, cold %zu of %zu pages, thread page reads before %llu\n",
                     static_cast<unsigned long long>(gDeterministicFrames.load()), file,
                     static_cast<unsigned long long>(entry->length), entry->name != nullptr ? entry->name : "?", data,
                     cold.cold, cold.pages, thread_page_reads_since_last());
    }
    return data;
}

void svc_asset_unmap(void*, void* data, uint64_t size) {
    const bool trace_reads = ::galaxy::diagnosing(::galaxy::kDiagnoseFileReads);
    if (trace_reads) {
        std::fprintf(stderr, "[read] frame %llu unmapped %p size %llu\n", static_cast<unsigned long long>(gDeterministicFrames.load()), data, static_cast<unsigned long long>(size));
    }
    gPak.store.unmap_private(data, static_cast<std::size_t>(size));
}

// A read of the game's file, on whichever thread asks (asset_read's, or the reader thread of asset_read_async: `ahead`).
int32_t read_asset(int32_t file, uint64_t file_offset, uint32_t size, void* dst, bool ahead) {
    // --diagnostics file-reads: each read with the frame it came on: two runs of deterministic mode compare by it. A read
    // ahead (a stream's blocks) is done when the reader gets to it, so its line names no frame.
    const bool trace_reads = ::galaxy::diagnosing(::galaxy::kDiagnoseFileReads);
    const bool provided = galaxy::luma_assets::is_provided(file);
    const std::optional<galaxy::assets::Entry> entry =
        provided ? galaxy::luma_assets::provided_entry(file) : asset_table().entry(file);
    if (trace_reads && ahead) {
        std::fprintf(stderr, "[read] ahead entry %d at %llu size %u %s\n", file, static_cast<unsigned long long>(file_offset), size,
                     entry && entry->name != nullptr ? entry->name : "?");
    } else if (trace_reads) {
        const auto cold = entry && !provided && file_offset <= entry->length && entry->length - file_offset >= size
                              ? gPak.store.residency(entry->position + file_offset, size)
                              : galaxy::assets::AssetStore::Residency{};
        std::fprintf(stderr, "[read] frame %llu entry %d at %llu size %u %s, cold %zu of %zu pages, thread page reads before %llu\n",
                     static_cast<unsigned long long>(gDeterministicFrames.load(std::memory_order_relaxed)), file,
                     static_cast<unsigned long long>(file_offset), size, entry && entry->name != nullptr ? entry->name : "?",
                     cold.cold, cold.pages, thread_page_reads_since_last());
    }
    // A test's failing drive (the extension's unreadable_files; a test run's GALAXY_TEST_UNREADABLE, which the shipped
    // program never names: tools/release_check.ps1 refuses a test switch in it): every read of the file fails as a lost
    // drive's does; the first is logged.
    if (entry && entry->name != nullptr && galaxy::extensions::unreadable(entry->name)) {
        static std::mutex said_lock;
        static std::vector<int32_t> said;
        const std::lock_guard<std::mutex> hold(said_lock);
        if (std::find(said.begin(), said.end(), file) == said.end()) {
            said.push_back(file);
            log_line("host:", ("test: a read of " + std::string(entry->name) + " fails (a test's unreadable file)").c_str());
        }
        return -1;
    }
    if (provided) {
        return galaxy::luma_assets::provided_read(file, file_offset, size, dst) ? static_cast<int32_t>(size) : -1;
    }
    if (!entry || file_offset > entry->length || entry->length - file_offset < size ||
        !gPak.store.read(entry->position + file_offset, size, dst)) {
        return -1;
    }
    return static_cast<int32_t>(size);
}

int32_t svc_asset_read(void*, int32_t file, uint64_t file_offset, uint32_t size, void* dst) {
    const galaxy::NamedWait waiting("a read of the game's files");
    test_drive_delay();
    gFileReads.fetch_add(1, std::memory_order_relaxed);
#if defined(NEBULA_HOST_RENDERER)
    galaxy::bench::note_read(size);  // a benchmark's read count (benchmark.h); only the renderer hosts run one
#endif
    return read_asset(file, file_offset, size, dst, false);
}

// The reads that do not wait (asset_read_async): one reader thread of the host's, made at the first, for the process's life.
// The tests' drive delays are on that thread, where they belong: disc_read_delay_us, which no step waits for, and
// read_ahead_delay_steps, a read done that many game steps after the step it was asked on (the same latency on a fast
// machine as on a slow one: the play's clock is the steps).
galaxy::assets::AsyncReader& async_reader() {
    static galaxy::assets::AsyncReader reader([](int32_t file, uint64_t offset, uint32_t size, void* dst, uint64_t asked) {
        test_drive_delay();
        const uint32_t steps = galaxy::extensions::read_ahead_delay_steps();
        while (steps != 0u && gDeterministicFrames.load(std::memory_order_acquire) < asked + steps) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        return read_asset(file, offset, size, dst, true);
    });
    return reader;
}

// Fixed steps, a test's delay in steps: each read's due step, in the order asked, and how many were due so far.
std::mutex gReadsDueLock;
std::deque<uint64_t> gReadsDue;
uint64_t gReadsWereDue = 0;

int32_t svc_asset_read_async(void*, int32_t file, uint64_t file_offset, uint32_t size, void* dst, int32_t* status) {
    const uint64_t now = gDeterministicFrames.load(std::memory_order_acquire);
    if (!deterministic_mode() || galaxy::extensions::disc_read_delay_us() != 0u) {
        return async_reader().submit(file, file_offset, size, dst, status, now);
    }
    // Fixed steps: the step a read is done on is the test's, never the machine's (a busy one gave the title its music, and
    // so its logo, some steps later: safestart/6604, 12-27). Without a delay it is done before the call returns, as every
    // other read is; with read_ahead_delay_steps, at its step (reads_due).
    if (const uint32_t steps = galaxy::extensions::read_ahead_delay_steps(); steps != 0u) {
        const std::lock_guard<std::mutex> lock(gReadsDueLock);
        const int32_t given = async_reader().submit(file, file_offset, size, dst, status, now);
        if (given != NEBULA_READ_BUSY) {
            gReadsDue.push_back(now + steps);
        }
        return given;
    }
    const int32_t done = read_asset(file, file_offset, size, dst, true);
    std::atomic_thread_fence(std::memory_order_release);
    *status = done < 0 ? NEBULA_READ_FAILED : done;  // as the reader stores it (async_read.cpp)
    return NEBULA_READ_PENDING;
}

// Fixed steps: waits until the reads whose step has come are done.
void reads_due(uint64_t now) {
    uint64_t due = 0;
    {
        const std::lock_guard<std::mutex> lock(gReadsDueLock);
        while (!gReadsDue.empty() && gReadsDue.front() <= now) {
            gReadsDue.pop_front();
            ++gReadsWereDue;
        }
        due = gReadsWereDue;
    }
    const galaxy::NamedWait waiting("a read that is due (a test's fixed steps)");
    while (due != 0u && async_reader().done() < due) {
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
}

const char* svc_game_id(void*) {
    return gPak.id;
}

void svc_frame_begun(void*, int black, uint32_t frame) {
    galaxy::luma_input::frame_begun();
#if defined(NEBULA_HOST_RENDERER) || defined(NEBULA_HOST_SDL)
    {
        // The mouse for input 1.5, as the window last saw it.
        namespace window = galaxy::render::host_window;
        galaxy::luma_input::MouseFrame mouse;
        mouse.x = window::mod_mouse_x.load(std::memory_order_relaxed);
        mouse.y = window::mod_mouse_y.load(std::memory_order_relaxed);
        mouse.width = static_cast<float>(window::backbuffer_width);
        mouse.height = static_cast<float>(window::backbuffer_height);
        mouse.buttons = window::mod_mouse_buttons.load(std::memory_order_relaxed);
        mouse.over = window::mod_mouse_over.load(std::memory_order_relaxed);
        mouse.present = window::mod_mouse_seen.load(std::memory_order_relaxed);
        mouse.wheel = static_cast<float>(window::mod_wheel.exchange(0, std::memory_order_relaxed)) / 120.0f;
        mouse.menu_open = galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible();
        galaxy::luma_input::mouse_frame(mouse);
    }
#endif
    gGameFrames.store(frame, std::memory_order_relaxed);
    gFrameShowsPicture.store(black == 0, std::memory_order_relaxed);
#if defined(NEBULA_HOST_RENDERER)
    if (const uint32_t at = gResultsFrame.load(std::memory_order_acquire); at != 0u && frame >= at) {
        gResultsFrame.store(0u, std::memory_order_relaxed);
        std::filesystem::path result;
        {
            const std::lock_guard<std::mutex> lock(gResultsMutex);
            result.swap(gResultsPending);
        }
        log_line("host:", "the benchmark's results open");
        galaxy::render::host_window::open_native_settings_results(result);
    }
#endif
#if defined(NEBULA_HOST_RENDERER)
    // --diagnostics frame-times: each frame's time, where a scripted press begins (press-to-present measurements).
    if (::galaxy::diagnosing(::galaxy::kDiagnoseFrameTimes)) std::fprintf(stderr, "[latency] frame=%u qpc=%lld\n", frame, static_cast<long long>(galaxy::qpc_now()));
#endif
#if defined(NEBULA_HOST_RENDERER)
    // Every platform's timeline: the measures find a stage's first frame and its steps by it (P-334: the SDL hosts wrote none).
    galaxy::timeline::record(galaxy::timeline::Event::GameFrame, frame, 0u);
    if (frame >= kBootFrames) {
        end_boot_fast("start's frames run out");
    }
#endif
    galaxy::extensions::frame({frame});
    // Dev mode's reloads (reload.md 4): a request looked for every 30 frames, a reload's steps; nothing without --mod-dev.
    galaxy::mods::dev_frame();
    // The Mods screens' answers to mods' requests (galaxy/mod_screens.h), on the game thread at the frame's start.
    galaxy::mods::run_screen_answers();
#if defined(NEBULA_HOST_RENDERER)
    {
        // While the start runs ahead, one frame a display period goes to the screen.
        bool present = true;
        if (gBootFast.load(std::memory_order_relaxed) && !deterministic_mode()) {
            static Clock::time_point shown{};
            const Clock::time_point now = Clock::now();
            present = now - shown >= std::chrono::milliseconds(16);
            if (present) shown = now;
        }
        // The renderer's newest picture, or black while the game shows black.
        submit_frame(present, black != 0);
    }
    // Miis imported from the settings while the game runs: the game reads the library again.
    if (const auto placed = galaxy::host::take_mii_installs(); !placed.empty()) {
        gModule.mii_changed();
        std::fprintf(stderr, "[mii] %zu imported while running\n", placed.size());
    }
    // The output's shape (the window's, or the chosen aspect) is latched for the next frame the game builds. Each
    // queued frame carries the shape it was built with and is fitted with it (drawn_display_aspect), so no picture is
    // fitted with another frame's camera and layouts, and the game does not wait for the queue (N-1081).
    {
        const auto client = galaxy::render::aspect_latch_extent();
        if (client.width > 1 && client.height > 1 &&
            galaxy::display_aspect_change_pending(client.width, client.height)) {
            galaxy::latch_display_aspect(client.width, client.height);
        }
    }
#else
    (void)black;
#endif
}

// The shape the game draws for (display_native.c turns it into the game's screen width and camera aspect): the
// latched output shape; headless, 16:9.
static_assert(galaxy::kNarrowestContentAspect == NEBULA_DISPLAY_NARROWEST_ASPECT &&
              galaxy::kWidestContentAspect == NEBULA_DISPLAY_WIDEST_ASPECT, "host and game clamp to one range");
uint32_t svc_display_extent(void*) {
#if defined(NEBULA_HOST_RENDERER)
    return static_cast<uint32_t>(galaxy::g_display_aspect_word.load(std::memory_order_acquire));
#else
    return 0;
#endif
}

// While their files cook at the start: the phase NEBULA_OPTION_PREPARATION reports, and where the cooker says how far it is.
std::atomic<uint32_t> gModsPreparing{0u};
#if defined(NEBULA_HOST_RENDERER)
bool gPipelinesPrepared = false;
#endif
fs::path gModsProgressFile;

#if defined(NEBULA_HOST_RENDERER)
// NEBULA_OPTION_SCENE_TEXTURES: a loaded scene waits for the texture packs' replacements of the textures it made. They are
// the texture operations queued when it first asks; it waits until the render thread has applied them and none of their
// replacements is loading or uploading, at most kSceneTexturesMostMs. Not with texture packs off, nor in deterministic
// mode (the frames waited would be the machine's).
struct SceneTexturesWait {
    bool waiting = false;
    uint64_t ops = 0u;
    std::chrono::steady_clock::time_point since{};
};
SceneTexturesWait gSceneTexturesWait;
constexpr int64_t kSceneTexturesMostMs = 20000;

bool scene_textures_wait() {
    galaxy::render::TextureStore& store = galaxy::render::textures();
    SceneTexturesWait& wait = gSceneTexturesWait;
    if (deterministic_mode() || !galaxy::render::get_render_config().texture_packs) {
        store.set_replacements_hurried(false);
        wait.waiting = false;
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!wait.waiting) {
        wait.waiting = true;
        wait.ops = store.queued_ops();
        wait.since = now;
    }
    const int64_t waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - wait.since).count();
    const bool ready = store.applied_ops() >= wait.ops && store.replacements_coming() == 0u;
    if (!ready && waited < kSceneTexturesMostMs) {
        store.set_replacements_hurried(true);
        return true;
    }
    store.set_replacements_hurried(false);
    wait.waiting = false;
    if (!ready) {
        const std::string text = "the scene starts with replacements still loading (" + std::to_string(waited) + " ms)";
        log_line("texture-pack:", text.c_str());
    } else if (waited >= 100) {
        const std::string text = "the scene waited " + std::to_string(waited) + " ms for its replacements";
        log_line("texture-pack:", text.c_str());
    }
    return false;
}

// A wait for the pipelines, the workers raised to the normal priority meanwhile, for as long as they keep being made
// (load_wait.h). `start` (NEBULA_OPTION_PREPARATION): the first start's behind its preparing screen, and the one after the
// programs, the driver or the settings changed, for everything the settings need. Else a loaded scene's
// (NEBULA_OPTION_SCENE_PIPELINES), for its raster's; none before the start's, whose screen the game makes after its first load.
// The screen steps meanwhile; play then starts with no creation in flight that a Present waits for (present_gate.h). In
// deterministic mode the frames waited would be the machine's: the game never waits, and the render thread makes them before
// its next picture instead (drain_pipelines).
galaxy::LoadWait gScenePipelinesWait;

bool pipelines_wait(bool start) {
    if (deterministic_mode()) {
        galaxy::render::drain_pipelines();
        gScenePipelinesWait = {};
        return false;
    }
    if (!start && !gPipelinesPrepared) {
        return false;
    }
    const galaxy::render::PipelineProgress progress = galaxy::render::pipeline_progress();
    const uint32_t left = start ? progress.left_for_start() : progress.left_for_load();
    if (gScenePipelinesWait.waits(left, progress.done + progress.passes_done, std::chrono::steady_clock::now())) {
        galaxy::render::set_pipelines_hurried(true);
        return true;
    }
    galaxy::render::set_pipelines_hurried(false);
    galaxy::render::request_pipeline_save();  // a load's end
    const int64_t waited = gScenePipelinesWait.waited().count();
    const std::string who = start ? "the start" : "the scene";
    if (left != 0u) {
        const std::string text = who + " goes on with " + std::to_string(left) + " pipelines still to make (" +
                                 std::to_string(waited) + " ms)";
        log_line("pipelines:", text.c_str());
    } else if (waited >= 100) {
        const std::string text = who + " waited " + std::to_string(waited) + " ms for its pipelines";
        log_line("pipelines:", text.c_str());
    }
    return false;
}
#endif

// The groups of the last NEBULA_OPTION_RENDER_PATHS (game thread).
uint32_t gRenderPathsNew = 0u;

// NEBULA_OPTION_DEV_PRESET_SAVE: whether the start plays on Dev Mode's 120-star preset saves (after gDevStart).
bool dev_preset_saves();

// What the corner displays keep clear of inside the picture, as the game's canvas has it (ui/safe_area.h): a cutout in a corner, never a
// strip the system keeps for its gestures.
galaxy::ui::SafeInsets picture_safe_insets() {
    const LumaSystemDisplay display = galaxy::luma_system::current_display();
#if defined(NEBULA_HOST_RENDERER)
    const double aspect = galaxy::latched_content_aspect();
#else
    const double aspect = 0.0;
#endif
    return galaxy::ui::picture_insets(display.width, display.height, galaxy::luma_system::corner_insets(), aspect);
}

#if defined(NEBULA_HOST_RENDERER)
galaxy::input::PadBattery hand_battery();  // after the input's own state, below
#endif

uint32_t svc_option(void*, uint32_t what) {
    switch (what) {
    case NEBULA_OPTION_TEXT_SPEED:
#if defined(NEBULA_HOST_RENDERER)
        return std::clamp(galaxy::get_runtime_settings().text_speed, 1u, 4u);
#else
        return 1;
#endif
    case NEBULA_OPTION_PIXEL_LIT:
#if defined(NEBULA_HOST_RENDERER)
    {
        const galaxy::render::RenderConfig render = galaxy::render::get_render_config();
        return galaxy::render::lights_at_pixel(render) ? 1u : 0u;
    }
#else
        return 0;
#endif
    case NEBULA_OPTION_EFFECT_LIGHT:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::lights_effects(galaxy::render::get_render_config()) ? 1u : 0u;
#else
        return 0;
#endif
    case NEBULA_OPTION_INPUT_MODE:
#if defined(NEBULA_HOST_RENDERER)
        switch (galaxy::get_runtime_input_mode_state().mode) {
        case galaxy::RuntimeInputMode::Controller: return NEBULA_INPUT_MODE_CONTROLLER;
        case galaxy::RuntimeInputMode::RealWiimote:
        case galaxy::RuntimeInputMode::WiimoteMotion: return NEBULA_INPUT_MODE_WII_REMOTE;
        case galaxy::RuntimeInputMode::Phone:
        case galaxy::RuntimeInputMode::Auto: return NEBULA_INPUT_MODE_AUTO;
        case galaxy::RuntimeInputMode::KeyboardMouse: break;
        }
#endif
        return NEBULA_INPUT_MODE_KEYBOARD_MOUSE;
    case NEBULA_OPTION_MENU_TEXT_SIZE:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::get_runtime_settings().menu_text_size;
#else
        return 0;
#endif
    case NEBULA_OPTION_MODS_CHANGED:
        if (galaxy::extensions::mods_changed()) {
            return 1u;
        }
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::native_settings_mods_changed() ? 1u : 0u;
#else
        return 0;
#endif
    case NEBULA_OPTION_WINDOW_WIDTH_DP:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::host::window_width_dp();
#else
        return 0;
#endif
    case NEBULA_OPTION_BLOOM:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::bloom_route();
#else
        return 0;
#endif
    case NEBULA_OPTION_PREPARE_KIND:
        return gModsPreparing.load(std::memory_order_acquire) != 0u ? 1u : 2u;
    case NEBULA_OPTION_PREPARATION: {
        const uint32_t mods = gModsPreparing.load(std::memory_order_acquire);
        if (mods != 0u) {
            return mods;
        }
#if defined(NEBULA_HOST_RENDERER)
        if (!gPipelinesPrepared && !pipelines_wait(true)) {
            gPipelinesPrepared = true;
            galaxy::render::set_start_prepared();
        }
        return gPipelinesPrepared ? 0u : galaxy::start_wait_phase(galaxy::render::pipeline_progress().compiles, gScenePipelinesWait.waited());
#else
        return 0u;
#endif
    }
    case NEBULA_OPTION_PREPARE_PROGRESS: {
        if (gModsPreparing.load(std::memory_order_acquire) == 0u) {
#if defined(NEBULA_HOST_RENDERER)
            return galaxy::render::pipeline_progress().share();
#else
            return 0u;
#endif
        }
        std::ifstream in(gModsProgressFile);
        uint64_t done = 0;
        uint64_t total = 0;
        in >> done >> total;
        return total != 0u ? static_cast<uint32_t>(done * 10000u / total) : 0u;
    }
    case NEBULA_OPTION_DIAGNOSE_SCENE_LOADS:
        return ::galaxy::diagnosing(::galaxy::kDiagnoseSceneLoads) ? 1u : 0u;
    case NEBULA_OPTION_CHECK_MATERIAL_ROWS:
        return ::galaxy::diagnosing(::galaxy::kDiagnoseMaterialRows) ? 1u : 0u;
    case NEBULA_OPTION_RENDER_PATHS:
        // Game thread only: the groups stay for the NEBULA_OPTION_RENDER_PATHS_NEW that follows.
        return galaxy::extensions::render_paths(gGameFrames.load(std::memory_order_relaxed), gRenderPathsNew);
    case NEBULA_OPTION_RENDER_PATHS_NEW:
        return gRenderPathsNew;
    case NEBULA_OPTION_RUN_ALL:
        return galaxy::extensions::run_all() != 0u ? 1u : 0u;
    case NEBULA_OPTION_CHECK_KEPT_STEPS:
        return ::galaxy::diagnosing(::galaxy::kDiagnoseKeptSteps) ? 1u : 0u;
    case NEBULA_OPTION_TOUCH_POINTER:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::host::touch_pointer_state();
#else
        return 0;
#endif
    case NEBULA_OPTION_GRAPHICS_BACKEND:
        // draw.native's LumaDrawNativeBackend: the renderer this program was built with (one a session). 0 where there
        // is none (draw.native's functions are not called).
#if defined(NEBULA_HOST_RENDERER) && defined(NEBULA_HOST_D3D12)
        return 1u;
#elif defined(NEBULA_HOST_RENDERER) && defined(NEBULA_GPU_D3D11)
        return 3u;
#elif defined(NEBULA_HOST_RENDERER) && defined(__APPLE__)
        return 4u;  // Metal: the one renderer on Apple's systems
#elif defined(NEBULA_HOST_RENDERER)
        return 2u;
#else
        return 0u;
#endif
    case NEBULA_OPTION_SCENE_TEXTURES:
#if defined(NEBULA_HOST_RENDERER)
        return scene_textures_wait() ? 1u : 0u;
#else
        return 0u;
#endif
    case NEBULA_OPTION_SCENE_PIPELINES:
#if defined(NEBULA_HOST_RENDERER)
        return pipelines_wait(false) ? 1u : 0u;
#else
        return 0u;
#endif
    case NEBULA_OPTION_SHOW_FPS:
        // Never in a benchmark's measured pictures or a test's kept ones; the plain host (no renderer) has no counter.
#if defined(NEBULA_HOST_RENDERER)
        if (galaxy::bench::running() || galaxy::extensions::attached()) {
            return 0u;
        }
        return static_cast<uint32_t>(galaxy::get_runtime_settings().show_fps);
#else
        return 0u;
#endif
    case NEBULA_OPTION_DISTANCE_MODELS:
        // An actor's distance model only in a run of --diagnostics distance-models (the console's levels: the proof of a
        // model's levels): no level of the far scenery governor asks for one (detail_governor.h).
        if ((::galaxy::launch_args().diagnostics & ::galaxy::kDiagnoseDistanceModels) != 0u) {
            return 1u;
        }
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::detail_allows_distance_models(
                   galaxy::render::get_render_config().draw_distance == galaxy::render::DrawDistance::Auto,
                   galaxy::render::g_detail_eased.load(std::memory_order_relaxed))
                   ? 1u
                   : 0u;
#else
        return 0u;
#endif
    case NEBULA_OPTION_CONSOLE_DISTANCE:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::console_draw_distance(galaxy::render::get_render_config()) ? 1u : 0u;
#else
        return 0u;
#endif
    case NEBULA_OPTION_MOVIE_ASPECT:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::replacement_movie_size();
#else
        return 0u;
#endif
    case NEBULA_OPTION_TOUCH_CONTROLS:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::host::touch_controls_present() ? 1u : 0u;
#else
        return 0u;
#endif
    case NEBULA_OPTION_PRESENT_RATE: {
#if defined(NEBULA_HOST_RENDERER)
        const double hz = galaxy::render::host_window::shown_hz();
        return hz > 0.0 && hz < 1.0e6 ? static_cast<uint32_t>(hz * 100.0 + 0.5) : 0u;
#else
        return 0u;
#endif
    }
    case NEBULA_OPTION_SAFE_TOP_RIGHT: {
        const LumaSystemDisplay display = galaxy::luma_system::current_display();
        if (display.width == 0u || display.height == 0u) {
            return 0u;
        }
        const uint64_t top = uint64_t{display.safe_top} * 1000u / display.height;
        const uint64_t right = uint64_t{display.safe_right} * 1000u / display.width;
        return static_cast<uint32_t>(std::min<uint64_t>(top, 0xFFFFu) | (std::min<uint64_t>(right, 0xFFFFu) << 16));
    }
    case NEBULA_OPTION_SAFE_TOP_LEFT: {
        const LumaSystemDisplay display = galaxy::luma_system::current_display();
        if (display.width == 0u || display.height == 0u) {
            return 0u;
        }
        const uint64_t top = uint64_t{display.safe_top} * 1000u / display.height;
        const uint64_t left = uint64_t{display.safe_left} * 1000u / display.width;
        return static_cast<uint32_t>(std::min<uint64_t>(top, 0xFFFFu) | (std::min<uint64_t>(left, 0xFFFFu) << 16));
    }
    case NEBULA_OPTION_PICTURE_SAFE_TOP_LEFT: {
        const galaxy::ui::SafeInsets safe = picture_safe_insets();
        return galaxy::ui::pack_insets(safe.top, safe.left);
    }
    case NEBULA_OPTION_PICTURE_SAFE_BOTTOM_RIGHT: {
        const galaxy::ui::SafeInsets safe = picture_safe_insets();
        return galaxy::ui::pack_insets(safe.bottom, safe.right);
    }
    case NEBULA_OPTION_HUD:
#if defined(NEBULA_HOST_RENDERER)
    {
        const galaxy::HudSettings hud = galaxy::get_runtime_settings().hud;
        return static_cast<uint32_t>(hud.shape) | std::min(hud.margin, 15u) << 8u | std::clamp(hud.scale, 70u, 160u) << 16u;
    }
#else
        return 100u << 16u;
#endif
    case NEBULA_OPTION_PAD_BATTERY:
#if defined(NEBULA_HOST_RENDERER)
        if (galaxy::bench::running() || galaxy::extensions::attached()) {
            return 0u;
        }
        return galaxy::input::battery_sign_word(hand_battery(), galaxy::get_runtime_settings().hud.battery);
#else
        return 0u;
#endif
    case NEBULA_OPTION_PLAY_AIDS:
#if defined(NEBULA_HOST_RENDERER)
    {
        const galaxy::AccessSettings access = galaxy::get_runtime_settings().access;
        return NEBULA_AID_GIVEN | (access.speaker_names ? NEBULA_AID_SPEAKER_NAMES : 0u) |
               (access.toggle_crouch ? NEBULA_AID_TOGGLE_CROUCH : 0u) | (access.hold_to_spin ? NEBULA_AID_HOLD_TO_SPIN : 0u) |
               (access.early_spin ? NEBULA_AID_EARLY_SPIN : 0u) | (access.comet_badges ? NEBULA_AID_COMET_BADGES : 0u) |
               (access.clear_pointer ? NEBULA_AID_CLEAR_POINTER : 0u) | (access.reduce_motion ? NEBULA_AID_REDUCE_MOTION : 0u) |
               (access.high_contrast ? NEBULA_AID_HIGH_CONTRAST : 0u) |
               (access.no_cutscene_letterbox ? NEBULA_AID_NO_CUTSCENE_LETTERBOX : 0u) |
               (access.assist_mode ? NEBULA_AID_ASSIST_MODE : 0u);
    }
#else
        return 0u;
#endif
    case NEBULA_OPTION_SCREEN_SHAKE:
#if defined(NEBULA_HOST_RENDERER)
        return std::min(galaxy::get_runtime_settings().access.screen_shake, 100u);
#else
        return 100u;
#endif
    case NEBULA_OPTION_DIALOGUE:
#if defined(NEBULA_HOST_RENDERER)
    {
        const galaxy::AccessSettings access = galaxy::get_runtime_settings().access;
        return std::clamp(access.subtitle_scale, 80u, 180u) | std::min(access.subtitle_backing, 100u) << 16u;
    }
#else
        return 100u;
#endif
    case NEBULA_OPTION_DEV_PRESET_SAVE:
        return dev_preset_saves() ? 1u : 0u;
    case NEBULA_OPTION_DEV_TEXT_RELOAD:
        return static_cast<uint32_t>(galaxy::mods::text_reload_asked());
    case NEBULA_OPTION_DEVICES_REMADE:
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::devices_remade();
#else
        return 0u;
#endif
    case NEBULA_OPTION_LOOK:
#if defined(NEBULA_HOST_RENDERER)
    {
        const galaxy::render::RenderConfig render = galaxy::render::get_render_config();
        return render.ray_tracing_enabled && galaxy::render::rt::rt_active() ? 2u : render.enhanced_lighting || render.ray_tracing_enabled ? 1u : 0u;
    }
#else
        return 0;
#endif
    default:
        return 0;
    }
}

static_assert(int{galaxy::saves::kDone} == NEBULA_SAVE_DONE && int{galaxy::saves::kNoFile} == NEBULA_SAVE_NO_FILE &&
                  int{galaxy::saves::kTooLarge} == NEBULA_SAVE_TOO_LARGE &&
                  int{galaxy::saves::kFailed} == NEBULA_SAVE_FAILED && int{galaxy::saves::kHeld} == NEBULA_SAVE_HELD,
              "save results are the game's");

// The save half of the Mods page's REMOVED MODS line (services/save.md 5, services/mods.md 8): the mods' global files,
// luma/<id>.bin in the save folder. Any thread: a removed mod runs nothing, so its file is only read or deleted here.
fs::path mod_files_folder() {
    fs::path folder;
    return save_folder_path(gSaveDataPath.c_str(), &folder) ? folder / fs::path(galaxy::saves::kModFolder) : fs::path();
}

void kept_save_ids(std::vector<std::string>& out) {
    const fs::path folder = mod_files_folder();
    std::error_code error;
    if (folder.empty() || !fs::is_directory(folder, error)) {
        return;
    }
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::error_code status;
        if (it->is_regular_file(status) && it->path().extension() == ".bin") {
            out.push_back(galaxy::path_text(it->path().stem()));
        }
    }
}

fs::path kept_save_file(std::string_view id) {
    const fs::path folder = mod_files_folder();
    const std::string name = std::string(id) + ".bin";
    return folder.empty() || !galaxy::saves::is_plain_name(name) ? fs::path() : folder / fs::path(name);
}

std::uint64_t kept_save_bytes(std::string_view id) {
    const fs::path file = kept_save_file(id);
    std::error_code error;
    const std::uintmax_t size = file.empty() ? 0u : fs::file_size(file, error);
    return error ? 0u : static_cast<std::uint64_t>(size);
}

void forget_save(std::string_view id) {
    const fs::path file = kept_save_file(id);
    std::error_code error;
    if (!file.empty()) {
        fs::remove(file, error);
    }
}

// A save file operation on the save worker (the game polls the status): galaxy/save_files.h in the game's save folder
// (gSaveDataPath under the save folder, or a mod's save folder).
std::atomic<int> gSavesPending{0};
// The facts file of the mods' store attached this run (cook_mod_files), read into the mod log at the mods' start.
fs::path gCookFacts;
// Each planned file's store path and its mod: the cook's facts name the mod by it (mod-log.md 9).
std::vector<std::pair<std::string, std::string>> gCookOwners;
// The exit waits here for the saves still on the worker (bounded: finish_and_exit). The game never waits on a request:
// it polls the status word the worker stores (galaxy::saves::store_status).
std::mutex gSavesMutex;
std::condition_variable gSavesDone;

// A save import that stopped half way and cannot be undone yet leaves the main save folder half old and half new
// (save_transfer::recover_import): nothing of it is read or written until it is undone. Every save request tries again;
// with no journal that costs one question of the file system. On the save worker.
bool saves_half_imported() {
#if !defined(NEBULA_HOST_RENDERER)
    return false;  // no menu, no import
#else
    const fs::path& root = gModSaveRoot.empty() ? gSaveRoot : gModSaveRoot;  // the saves the game plays
    if (root.empty()) return false;
    bool unfinished = false;
    const std::string said = galaxy::save_transfer::recover_import(root, &unfinished);
    static bool told = false;
    if (!said.empty() && !(unfinished && told)) log_line("saves:", said.c_str());
    told = unfinished;
    return unfinished;
#endif
}

// gFs stays one worker taking its queue in order (FIFO): the game's save, save.global's luma/<id>.bin writes and a
// broken file's luma/<id>.bin.broken copy rely on a later request never passing an earlier one.
uint32_t svc_save_session(void*, uint32_t mode) {
#if defined(NEBULA_HOST_RENDERER)
    if (galaxy::bench::running()) return 0;
#endif
    gSessionSaves.set_mode(mode);
    return 1;
}

void svc_save_request(void*, const NebulaSaveRequest* request) {
    gSaveOps.fetch_add(1, std::memory_order_relaxed);
#if defined(NEBULA_HOST_RENDERER)
    if (galaxy::bench::running()) {  // a benchmark's blank save, in memory: the player's files are not opened
        *request->status = galaxy::bench::save_request(static_cast<int>(request->op), request->name != nullptr ? request->name : "",
                                                       request->buffer, request->size, request->length);
        return;
    }
#endif
    // A mod's session save (save.session): in memory, answered before anything is queued for the disk.
    if (std::int32_t done = 0; gSessionSaves.take(static_cast<int>(request->op), request->name != nullptr ? request->name : "",
                                                   request->buffer, request->size, request->length, &done)) {
        *request->status = done;
        return;
    }
    *request->status = NEBULA_SAVE_PENDING;
    gSavesPending.fetch_add(1, std::memory_order_acq_rel);
    const NebulaSaveRequest r = *request;
    const std::string name = r.name != nullptr ? r.name : "";
    auto operation = [r, name] {
        fs::path folder;
        galaxy::saves::Result result = galaxy::saves::kFailed;
        if (save_folder_path(gSaveDataPath.c_str(), &folder)) {
            // A mod's global file (services/save.md 7): "luma/<id>.bin" in the luma folder, made at its first write,
            // kept without backups; a file save.game's offer replaced (services/save.md 8): "luma/replaced/<name>",
            // written only. Any other name is the game's own file, a plain name in the save folder.
            std::string_view file = name;
            galaxy::saves::Backups backups = galaxy::saves::Backups::kKeep;
            bool placed = true;
            if (const std::string_view replaced = galaxy::saves::replaced_file_name(name); !replaced.empty()) {
                file = replaced;
                folder /= fs::path(galaxy::saves::kModFolder) / fs::path(galaxy::saves::kReplacedFolder);
                backups = galaxy::saves::Backups::kNone;
                std::error_code made;
                placed = r.op == NEBULA_SAVE_WRITE && (fs::create_directories(folder, made) || !made);
            } else if (name.starts_with(std::string(galaxy::saves::kModFolder) + "/")) {
                file = galaxy::saves::mod_file_name(name);
                folder /= fs::path(galaxy::saves::kModFolder);
                backups = galaxy::saves::Backups::kNone;
                std::error_code made;
                placed = !file.empty() && (r.op != NEBULA_SAVE_WRITE || fs::create_directories(folder, made) || !made);
            }
            if (placed && saves_half_imported()) {
                result = r.op == NEBULA_SAVE_READ ? galaxy::saves::kHeld : galaxy::saves::kFailed;
            } else if (placed) {
                switch (r.op) {
                case NEBULA_SAVE_READ:
                    result = galaxy::saves::read(folder, file, r.buffer, r.size, r.length);
                    break;
                case NEBULA_SAVE_WRITE:
                    // An extension's slow storage (a test's): the write takes this long longer.
                    if (const uint32_t delay_us = galaxy::extensions::save_write_delay_us(); delay_us != 0) {
                        std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
                    }
                    result = galaxy::saves::write(folder, file, r.buffer, r.size, backups);
                    break;
                case NEBULA_SAVE_DELETE:
                    result = galaxy::saves::remove(folder, file);
                    break;
                }
            }
        }
        galaxy::saves::store_status(r.status, result);
        if (gSavesPending.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            { const std::lock_guard<std::mutex> lock(gSavesMutex); }
            gSavesDone.notify_all();
        }
    };
    // Deterministic test mode: done before the call returns, as disc reads are, so the game's poll sees the same
    // status on the same frame every run.
    if (deterministic_mode()) {
        operation();
    } else {
        gFs.post(operation);
    }
}

// The settings the game asks the system for. The pointer mapping (native_input's virtual sensor bar) assumes the bar above
// the screen.
// The language folder the game plays this session (the setting at the game's first ask, as the data has it); a headless
// host plays English.
// The process's worker threads (galaxy/worker_pool.h; the game step's passes, P-040): each named as it starts; the
// first four sampled under --diagnostics profile.
void worker_start(unsigned index) {
    name_thread(L"Nebula Worker");
    static const char* const profiled[] = {"worker-1", "worker-2", "worker-3", "worker-4"};
    if (index < std::size(profiled)) galaxy::profiled_threads::add_current(profiled[index]);
}

// A pass of the game step on the process's worker threads.
void svc_parallel_for(void*, uint32_t count, uint32_t grain, void (*work)(void*, uint32_t, uint32_t), void* context) {
    galaxy::process_workers().run(count, grain, work, context);
}

#if defined(NEBULA_HOST_RENDERER)
// The language the disc's words and voices are in: the player's story language, else the one that fits Nebula's language.
galaxy::GameLanguage story_language() {
    const galaxy::RuntimeSettings settings = galaxy::get_runtime_settings();
    return galaxy::story_language_resolved(settings.language, settings.story_language);
}
#endif

// The sign of a mod's open microphone or camera (M-16).
uint32_t svc_device_sign(void*, uint32_t index, char* text, uint32_t capacity) {
#if defined(NEBULA_HOST_RENDERER)
    const std::string line = galaxy::ui::device_sign(index);
    if (text == nullptr || line.size() >= capacity) return 0;
    std::memcpy(text, line.c_str(), line.size() + 1u);
    return static_cast<uint32_t>(line.size());
#else
    (void)index;
    (void)text;
    (void)capacity;
    return 0;
#endif
}

// The player's last screenshot, and the card that says so (galaxy/render/screenshot.h).
uint32_t svc_screenshot_notice(void*, NebulaScreenshotNotice* out) {
#if defined(NEBULA_HOST_RENDERER)
    const auto notice = galaxy::render::screenshot_notice();
    if (!notice || out == nullptr) return 0;
    *out = {};
    out->id = notice->id;
    out->flags = (notice->saved ? NEBULA_SCREENSHOT_SAVED : 0u) | (notice->folder ? NEBULA_SCREENSHOT_FOLDER : 0u) |
                 (notice->opened ? NEBULA_SCREENSHOT_OPENED : 0u);
    std::snprintf(out->file, sizeof(out->file), "%s", notice->file.c_str());
    return 1;
#else
    (void)out;
    return 0;
#endif
}

uint32_t svc_screenshot_card(void*, const float* sides, uint32_t opens) {
#if defined(NEBULA_HOST_RENDERER)
    if (sides != nullptr) {
        return galaxy::render::screenshot::card_drawn({sides[0], sides[1], sides[2], sides[3], opens != 0u}) ? 1u : 0u;
    }
    galaxy::render::screenshot::card_gone();
#else
    (void)sides;
    (void)opens;
#endif
    return 0;
}

// The column of localization/NebulaText.tsv Nebula's own words are in, fixed with the language folder.
uint32_t svc_text_column(void*, char* column, uint32_t capacity) {
#if defined(NEBULA_HOST_RENDERER)
    const std::string name = galaxy::text_column_for_boot();
#else
    const std::string name = "UsEnglish";
#endif
    if (column == nullptr || name.size() >= capacity) return 0;
    std::memcpy(column, name.c_str(), name.size() + 1u);
    return static_cast<uint32_t>(name.size());
}

uint32_t svc_language_folder(void*, char* folder, uint32_t capacity) {
#if defined(NEBULA_HOST_RENDERER)
    const std::string name = galaxy::game_language_folder(gPak.store.game_id(), galaxy::game_language_for_boot());
#else
    // The release's own English folder, else any English, else the first the data has.
    const std::string_view id = gPak.store.game_id();
    const char release = id.size() >= 4u ? id[3] : 'E';
    const std::string own = release == 'P'   ? "EuEnglish"
                            : release == 'J' ? "JpEnglish"
                            : release == 'K' ? "KrEnglish"
                                             : "UsEnglish";
    const std::vector<std::string> folders = gPak.store.language_folders();
    std::string name = folders.empty() ? own : folders.front();
    for (const std::string& candidate : folders) {
        if (candidate == own) {
            name = candidate;
            break;
        }
        const bool english = candidate.size() > 2u && candidate.compare(2, std::string::npos, "English") == 0;
        if (english && name.find("English") == std::string::npos) name = candidate;
    }
#endif
    if (folder == nullptr || name.size() >= capacity) return 0;
    std::memcpy(folder, name.c_str(), name.size() + 1u);
    return static_cast<uint32_t>(name.size());
}

uint32_t svc_system_setting(void*, uint32_t item) {
    switch (item) {
    case NEBULA_SETTING_SOUND_MODE:
#if defined(NEBULA_HOST_RENDERER)
        // The Speakers choice against the device's last report (speaker_law.h): 0 mono, 1 stereo, 2 with a rear amount.
        return galaxy::audio::game_sound_mode(
            galaxy::audio::resolve_speakers(galaxy::get_runtime_settings().audio.speakers, galaxy::audio::device_speakers()));
#else
        return 1;  // stereo
#endif
    case NEBULA_SETTING_WIDESCREEN:
        return 1;
    case NEBULA_SETTING_REMOTE_SPEAKER: {
#if defined(NEBULA_HOST_RENDERER)
#if defined(NEBULA_REAL_WIIMOTE)
        const auto sink = galaxy::audio::remote_speaker_sink(0u, galaxy::host::real_wiimote_in_use(), galaxy::host::real_wiimote_speaker_ready());
#else
        const auto sink = galaxy::audio::RemoteSpeakerSink::Output;
#endif
        return galaxy::audio::remote_speaker_heard(sink, galaxy::get_runtime_settings().audio.wiimote_speaker) ? 1u : 0u;
#else
        return 0u;
#endif
    }
    default:
        return 0;
    }
}

// Player 1: Nebula's controls (the bindings, keyboard and mouse, controllers; a real Wii Remote while it is in use, its
// sensors translated by wiimote::Motion), as a controller with a move stick, connected from the start. The game's read
// takes the sample. Headless, the controller is at rest: not pointing, both hands at the neutral.
NebulaInputSample rest_input_sample() {
    NebulaInputSample sample{};
    sample.lean[2] = 1.0f;
    sample.sub_lean[2] = 1.0f;
    return sample;
}

#if defined(NEBULA_HOST_RENDERER)
// Unary plus: the two anonymous enums compared as numbers (C++20 deprecates enum-to-enum comparison).
static_assert(+NEBULA_BUTTON_A == +galaxy::input::kButtonA && +NEBULA_BUTTON_B == +galaxy::input::kButtonB &&
              +NEBULA_BUTTON_1 == +galaxy::input::kButton1 && +NEBULA_BUTTON_2 == +galaxy::input::kButton2 &&
              +NEBULA_BUTTON_PLUS == +galaxy::input::kButtonPlus && +NEBULA_BUTTON_MINUS == +galaxy::input::kButtonMinus &&
              +NEBULA_BUTTON_HOME == +galaxy::input::kButtonHome && +NEBULA_BUTTON_UP == +galaxy::input::kButtonUp &&
              +NEBULA_BUTTON_DOWN == +galaxy::input::kButtonDown && +NEBULA_BUTTON_LEFT == +galaxy::input::kButtonLeft &&
              +NEBULA_BUTTON_RIGHT == +galaxy::input::kButtonRight && +NEBULA_BUTTON_C == +galaxy::input::kButtonC &&
              +NEBULA_BUTTON_Z == +galaxy::input::kButtonZ,
              "the host's buttons are the game's");

NebulaInputSample input_sample(const galaxy::input::PlayerInput& input) {
    NebulaInputSample sample{};
    sample.buttons = galaxy::input::button_bits(input.buttons);
    sample.stick[0] = input.stick_x;
    sample.stick[1] = input.stick_y;
    sample.pointer_on = input.pointer_on ? 1u : 0u;
    sample.pointer[0] = input.pointer_x;
    sample.pointer[1] = input.pointer_y;
    if (input.has_roll) {
        sample.pointer_measures |= NEBULA_POINTER_ROLL;
        sample.roll[0] = input.roll_x;
        sample.roll[1] = input.roll_y;
    }
    if (input.has_distance) {
        sample.pointer_measures |= NEBULA_POINTER_DISTANCE;
        sample.distance = input.distance;
    }
    for (int i = 0; i < 3; ++i) {
        sample.lean[i] = input.lean[i];
        sample.sub_lean[i] = input.sub_lean[i];
    }
    return sample;
}

// A device's lean eased, and its spin held as presses: what a player does, one frame at a time.
class ControlsMotion {
public:
    void reset() {
        lean_ = sub_lean_ = {0.0f, 0.0f, 1.0f};
    }
    void apply(const galaxy::input::PlayerInput& input, NebulaInputSample& sample) {
        constexpr float kFollow = 0.15f;  // of the difference, each frame
        for (int i = 0; i < 3; ++i) {
            lean_[i] += kFollow * (input.lean[i] - lean_[i]);
            sub_lean_[i] += kFollow * (input.sub_lean[i] - sub_lean_[i]);
            sample.lean[i] = lean_[i];
            sample.sub_lean[i] = sub_lean_[i];
        }
        const bool again = galaxy::get_runtime_settings().access.hold_to_spin;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        sample.spin_presses = main_spin_.update(input.shake, again, now);
        sample.sub_spin_presses = sub_spin_.update(input.nunchuk_shake, again, now);
    }

private:
    galaxy::input::Lean lean_{0.0f, 0.0f, 1.0f};
    galaxy::input::Lean sub_lean_{0.0f, 0.0f, 1.0f};
    galaxy::input::SpinHold main_spin_;
    galaxy::input::SpinHold sub_spin_;
};
ControlsMotion gControlsMotion;
galaxy::input::wiimote::Motion gRemoteMotion;
// One sample is taken at a time: on the game's thread when it reads, and on the input thread while a real remote is in use.
std::mutex gInputSampleLock;
std::atomic<bool> gRemoteConnected{false};  // a real remote is connected
std::atomic<bool> gInputRead{false};  // the game has read its input
std::atomic<bool> gControlsInput{true};  // player 1 is the controls (not a real remote)
std::atomic<uint8_t> gInputNunchuk{1};
std::atomic<uint8_t> gInputBattery{4};
std::atomic<uint8_t> gInputConnected{1};

#if defined(NEBULA_HOST_RENDERER)
// The battery of what the player holds: the real Wii Remote's, or the controller that gave input last. Looked at twice a
// second (game thread).
galaxy::input::PadBattery hand_battery() {
    static unsigned tick = 0;
    static galaxy::input::PadBattery battery;
    if (tick++ % 30u != 0u) {
        return battery;
    }
    battery = {};
    if (!gControlsInput.load(std::memory_order_relaxed)) {
        battery = galaxy::input::remote_battery(gInputBattery.load(std::memory_order_relaxed));
        return battery;
    }
    const std::optional<galaxy::input::DeviceKey> device = galaxy::host::last_input_device();
    if (!device.has_value() || device->scheme == galaxy::input::ControlScheme::Keyboard) {
        return battery;
    }
    static std::array<galaxy::input::ControllerInfo, galaxy::input::kMaxControllers> connected{};
    const std::size_t count = galaxy::host::connected_controllers(connected);
    for (std::size_t i = 0; i < count; ++i) {
        if (connected[i].scheme == device->scheme && (connected[i].slot == device->slot || !battery.known())) {
            battery = connected[i].battery;
            if (connected[i].slot == device->slot) {
                break;
            }
        }
    }
    return battery;
}
#endif

// The chosen input mode has nothing to play with: the game shows its message (GameSystemErrorWatcher) until that changes.
// Looked at ten times a second.
bool input_device_missing(bool wii_remote) {
    static unsigned tick = 0;
    static bool missing = false;
    if (++tick % 10u != 0u) {
        return missing;
    }
    std::array<galaxy::input::ControllerInfo, galaxy::input::kMaxControllers> connected{};
    const bool controller = galaxy::host::connected_controllers(connected) != 0u;
#if defined(__ANDROID__) || (defined(NEBULA_HOST_APPLE) && TARGET_OS_IPHONE)
    // Its screen is always in hand.
    const bool own_controls = galaxy::get_runtime_input_mode_state().mode == galaxy::RuntimeInputMode::Auto;
#else
    const bool own_controls = false;
#endif
    missing = !own_controls && galaxy::input_missing(galaxy::get_runtime_input_mode_state().mode, controller, wii_remote,
                                                     galaxy::host::keyboard_or_mouse_attached());
    return missing;
}

// The controls now (under gInputSampleLock). Each read renews the motor's state (a stale one stops): the game's, or a
// mod's when stronger (input.rumble).
galaxy::input::PlayerInput controls_input() {
    const int32_t mode = gStarPointerMode.load(std::memory_order_relaxed);
    const uint8_t strength = std::max(gMotor.load(std::memory_order_relaxed), galaxy::luma_input::mod_rumble(0));
    galaxy::host::native_game_co_star_rumble(
        std::max(gMotor2.load(std::memory_order_relaxed), galaxy::luma_input::mod_rumble(1)));
    galaxy::host::native_game_rumble(strength, mode);
    galaxy::extensions::motor(strength);
    return galaxy::host::native_game_input(gGameFrames.load(std::memory_order_relaxed), mode,
                                           static_cast<uint8_t>(gTiltSection.load(std::memory_order_relaxed)));
}

// Whether the sample is someone playing: a button down, a stick pushed past its dead zone, a spin, or the pointer moved. Taken
// on the game's thread at each read, under gInputSampleLock; the time goes to the power policy (power_policy.h).
void note_input_activity(const NebulaInputSample& sample) {
    static float last_pointer[2] = {0.0f, 0.0f};
    constexpr float kStickPush = 0.25f;
    constexpr float kPointerMove = 0.01f;
    const bool pointer_moved = sample.pointer_on != 0u && (std::fabs(sample.pointer[0] - last_pointer[0]) > kPointerMove ||
                                                          std::fabs(sample.pointer[1] - last_pointer[1]) > kPointerMove);
    last_pointer[0] = sample.pointer[0];
    last_pointer[1] = sample.pointer[1];
    if (sample.buttons != 0u || std::fabs(sample.stick[0]) > kStickPush || std::fabs(sample.stick[1]) > kStickPush ||
        sample.spin_presses != 0u || sample.sub_spin_presses != 0u || pointer_moved) {
        gLastInputMs.store(steady_ms(), std::memory_order_relaxed);
    }
}
#endif

#if defined(NEBULA_HOST_RENDERER)
// The kind of device player 1 plays with now (LUMA_INPUT_DEVICE_*), for the input service: a real Wii Remote's motion
// (the remote branch of svc_input_read), a phone's on-screen controls, a controller, or the keyboard and mouse.
uint32_t main_device_kind(bool remote) {
    if (remote) {
        return LUMA_INPUT_DEVICE_MOTION;
    }
    if ((galaxy::extensions::flags() & NEBULA_EXT_CONTROLS_PAD) != 0u) {
        return LUMA_INPUT_DEVICE_PAD;  // a test extension's controller (its motor the extension's)
    }
    const std::optional<galaxy::input::DeviceKey> last = galaxy::host::last_input_device();
    if (!last || last->scheme == galaxy::input::ControlScheme::Keyboard) {
        return galaxy::host::touch_controls_present() ? LUMA_INPUT_DEVICE_TOUCH : LUMA_INPUT_DEVICE_KEYBOARD_MOUSE;
    }
    return LUMA_INPUT_DEVICE_PAD;
}

// Whether a mod's rumble reaches player 1's device: a controller whose motor the host drives (the controller worker on
// Windows, SDL's gamepads elsewhere; a test extension's, NEBULA_EXT_CONTROLS_PAD), or a real Wii Remote (its motor bit).
// None for the keyboard or a phone's screen.
bool main_motor(uint32_t device) {
    if (device == LUMA_INPUT_DEVICE_PAD && (galaxy::extensions::flags() & NEBULA_EXT_CONTROLS_PAD) != 0u) {
        return true;
    }
#if defined(NEBULA_REAL_WIIMOTE)
    if (device == LUMA_INPUT_DEVICE_MOTION) {
        return true;
    }
#endif
#if defined(_WIN32)
    return device == LUMA_INPUT_DEVICE_PAD && !galaxy::host::rumble_output_disabled();
#else
    return device == LUMA_INPUT_DEVICE_PAD;
#endif
}
#endif

// The players svc_input_read serves: player 1's live controls, and with the renderer player 2 (co-star mode).
enum HostPlayer : uint32_t {
    kHostPlayerMain,
#if defined(NEBULA_HOST_RENDERER)
    kHostPlayerCoStar,
#endif
    kHostPlayers
};

uint32_t svc_input_players(void*) {
    return kHostPlayers;
}

#if defined(NEBULA_HOST_RENDERER)
// A mod's live pause with the settings menu open: the scene plays on, and the menu takes the player's controls, so the
// game is given them at rest; a mod's injected input (luma_input game_read) still reaches it.
bool local_input_held() noexcept {
    return galaxy::live_pause::active() && gSettingsViewOpen.load(std::memory_order_relaxed);
}
#endif

#if defined(NEBULA_HOST_RENDERER)
// The game's thread: who plays player 2 (co-star mode), a line of the log at each change, so a run says why player 2 did
// or did not answer.
void note_player_two(galaxy::host::PlayerTwo by) {
    static galaxy::host::PlayerTwo before = galaxy::host::PlayerTwo::Nobody;
    if (by == before) {
        return;
    }
    before = by;
    log_line("input:", by == galaxy::host::PlayerTwo::Controller ? "player 2 plays with a controller"
                       : by == galaxy::host::PlayerTwo::Mouse    ? "player 2 plays with the mouse"
                                                                 : "nobody plays player 2");
}
#endif

uint32_t svc_input_read(void*, uint32_t player, NebulaInputDevice* device, NebulaInputSample* sample) {
#if defined(NEBULA_HOST_RENDERER)
    // A benchmark plays nothing: player 1's remote connected and at rest.
    if (galaxy::bench::running()) {
        if (device != nullptr) {
            *device = {};
            device->connected = player == kHostPlayerMain ? 1 : 0;
            device->nunchuk = device->connected;
            device->battery = device->connected != 0 ? 4 : 0;
        }
        if (player != kHostPlayerMain || sample == nullptr) return 0;
        // The controls are still read, for what reaches the host through them (a controller's B stops the run), and
        // the game is given none of it.
        if (gControlsInput.load(std::memory_order_acquire)) {
            const std::lock_guard<std::mutex> lock(gInputSampleLock);
            (void)controls_input();
        }
        *sample = rest_input_sample();
        gInputRead.store(true, std::memory_order_release);
        gInputRead.notify_one();
        return 1;
    }
#endif
    if (device != nullptr) {
        *device = {};
#if defined(NEBULA_HOST_RENDERER)
        // Player 2, when someone plays it (co-star mode): the pointer and its buttons, no move stick.
        if (player == kHostPlayerCoStar) {
            galaxy::input::PlayerInput co_star{};
            const galaxy::host::PlayerTwo by = galaxy::host::native_game_co_star(&co_star);
            note_player_two(by);
            if (by != galaxy::host::PlayerTwo::Nobody) {
                device->connected = 1;
                device->battery = 4;
                if (sample != nullptr) {
                    *sample = local_input_held() ? rest_input_sample() : input_sample(co_star);
                    // A controller, whose motor is player 2's (co_star_rumble), or the mouse beside player 1's only one.
                    const uint32_t kind =
                        by == galaxy::host::PlayerTwo::Controller ? LUMA_INPUT_DEVICE_PAD : LUMA_INPUT_DEVICE_KEYBOARD_MOUSE;
                    galaxy::luma_input::game_read(1u, sample, kind, main_motor(kind));
                    return 1;
                }
            }
            return 0;
        }
#endif
        if (player == kHostPlayerMain) {
            device->connected = 1;
#if defined(NEBULA_HOST_RENDERER)
            device->connected = gInputConnected.load(std::memory_order_relaxed);
            device->nunchuk = gInputNunchuk.load(std::memory_order_relaxed);
            device->battery = gInputBattery.load(std::memory_order_relaxed);
#else
            device->nunchuk = 1;
            device->battery = 4;
#endif
        }
    }
    if (player != 0 || sample == nullptr) {
        return 0;
    }
#if defined(NEBULA_HOST_RENDERER)
    gInputRead.store(true, std::memory_order_release);
    gInputRead.notify_one();
    if (gControlsInput.load(std::memory_order_acquire)) {
        const std::lock_guard<std::mutex> lock(gInputSampleLock);
        const galaxy::input::PlayerInput input = controls_input();
        *sample = input_sample(input);
        gControlsMotion.apply(input, *sample);
        if (local_input_held()) *sample = rest_input_sample();
        const bool missing = input_device_missing(gRemoteConnected.load(std::memory_order_relaxed));
        galaxy::host::set_input_missing_shown(missing);
        gInputConnected.store(missing ? 0u : 1u, std::memory_order_relaxed);
        const uint32_t device = missing ? LUMA_INPUT_DEVICE_NONE : main_device_kind(false);
        galaxy::luma_input::game_read(0u, sample, device, main_motor(device));
    } else {
        // The remote's samples read no controls: player 2 would stay as the last of those left it, a held button held.
        galaxy::host::rest_native_game_co_star();
        galaxy::input::wiimote::MotionFrame frame;
        // In a menu (the pause menu, the HOME menu, the settings, any pointer mode that is not play) the pointer holds still
        // through an A press (GitHub 148), and the motor stays off (CT1, below).
        const int32_t pointer_mode = gStarPointerMode.load(std::memory_order_relaxed);
        const bool in_menu = galaxy::render::home_menu_visible() || gSettingsViewOpen.load(std::memory_order_relaxed) ||
                             (pointer_mode >= 0 && static_cast<uint32_t>(pointer_mode) < galaxy::input::kStarPointerModeCount &&
                              galaxy::input::play_context_from_star_pointer_mode(static_cast<uint32_t>(pointer_mode)) !=
                                  galaxy::input::PlayContext::Play);
        const galaxy::input::PlayerInput input = gRemoteMotion.read(
            galaxy::input::tilt::section_of(gTiltSection.load(std::memory_order_relaxed)), frame, in_menu);
        *sample = input_sample(input);
        for (int i = 0; i < 3; ++i) {
            sample->lean[i] = frame.lean[i];
            sample->sub_lean[i] = frame.sub_lean[i];
        }
        sample->spin_presses = frame.spin_presses;
        sample->sub_spin_presses = frame.sub_spin_presses;
        if (local_input_held()) *sample = rest_input_sample();
        galaxy::luma_input::game_read(0u, sample, LUMA_INPUT_DEVICE_MOTION, main_motor(LUMA_INPUT_DEVICE_MOTION));
#if defined(NEBULA_REAL_WIIMOTE)
        // Its motor is on or off: a strength is how often it is on (the game's, or a mod's when stronger).
        static uint32_t motor_share = 0;
        motor_share += std::max(gMotor.load(std::memory_order_relaxed), galaxy::luma_input::mod_rumble(0));
        const bool motor_on = motor_share >= 255u;
        if (motor_on) {
            motor_share -= 255u;
        }
        galaxy::host::real_wiimote_set_rumble(motor_on);
        galaxy::host::real_wiimote_set_paused(in_menu);
#endif
    }
    note_input_activity(*sample);
    return 1;
#else
    // The headless host samples no controls: a controller at rest, which a mod's injection (input.inject) replaces.
    *sample = rest_input_sample();
    galaxy::luma_input::game_read(0u, sample, LUMA_INPUT_DEVICE_NONE, false);
    return 1;
#endif
}

void svc_input_control(void*, uint32_t player, uint32_t what, uint32_t value) {
#if defined(NEBULA_HOST_RENDERER)
    if (player == 0 && what == NEBULA_INPUT_RESET) {
        const std::lock_guard<std::mutex> lock(gInputSampleLock);
        gControlsMotion.reset();
        gRemoteMotion.reset();
        return;
    }
#endif
    if (player == 1 && what == NEBULA_INPUT_RUMBLE) {
        // Player 2's vibration (co-star mode): taken with the next input sample, as player 1's is renewed there.
        gMotor2.store(static_cast<uint8_t>(value), std::memory_order_relaxed);
        return;
    }
    if (player != 0 || what != NEBULA_INPUT_RUMBLE) {
        return;  // player 1's controller is never let go; player 2 only vibrates
    }
    gMotor.store(static_cast<uint8_t>(value), std::memory_order_relaxed);
#if defined(NEBULA_REAL_WIIMOTE)
    if (!galaxy::host::real_wiimote_in_use()) {
        galaxy::host::native_game_rumble(static_cast<uint8_t>(value), gStarPointerMode.load(std::memory_order_relaxed));
    }
#elif defined(NEBULA_HOST_RENDERER)
    galaxy::host::native_game_rumble(static_cast<uint8_t>(value), gStarPointerMode.load(std::memory_order_relaxed));
#endif
}

#if defined(NEBULA_HOST_RENDERER)
void input_thread() {
    if (deterministic_mode()) {
        return;  // the read takes the sample (svc_input_read)
    }
#if !defined(NEBULA_REAL_WIIMOTE)
    return;
#else
    name_thread(L"Nebula Host Input");
    gInputRead.wait(false, std::memory_order_acquire);
    const auto period = std::chrono::milliseconds(10);
    auto next = Clock::now() + period;
    galaxy::host::ensure_real_wiimote_started();
    // The remote's data reports, IR camera on: with its Nunchuk, buttons, accelerometer, IR and extension; without.
    galaxy::host::real_wiimote_set_report(0x37);
    galaxy::host::real_wiimote_set_ir(true);
    // A real Wii Remote: `remote` while one is connected (its calibration), `real` while the game plays with it.
    std::optional<galaxy::host::RealWiimoteConnection> remote;
    galaxy::input::wiimote::Reader reader;
    galaxy::input::wiimote::MotionPointer motion_pointer;
    bool real = false;
    std::optional<galaxy::input::DeviceKey> device_when_real;
    const auto use_remote = [&](bool on) {
        if (on == real || (on && !remote.has_value())) return;
        real = on;
        if (on) {
            galaxy::host::set_input_missing_shown(false);
            gInputConnected.store(1u, std::memory_order_relaxed);
        }
        galaxy::host::real_wiimote_set_active(on);
#if defined(NEBULA_HOST_SDL)
        galaxy::host::real_wiimote_taken(on);
#endif
        gControlsInput.store(!on, std::memory_order_release);
        gInputNunchuk.store(on ? (remote->nunchuk ? 1u : 0u) : 1u, std::memory_order_relaxed);
        gInputBattery.store(on ? remote->battery : 4u, std::memory_order_relaxed);
        device_when_real = galaxy::host::last_input_device();
        next = Clock::now() + period;
        log_line("[wiimote]", on ? "in use" : "keyboard, mouse and controllers in use");
    };
    for (;;) {
        // A real Wii Remote's reports become samples as they arrive: in the Wii Remote input mode while it is
        // connected, in Auto from its first button press until a key, a mouse button or a controller is used. The
        // keyboard, mouse and controllers are read every 10 ms meanwhile (for that, and the settings menu).
        std::array<uint8_t, 22> real_report{};
        std::size_t real_size = 0;
        galaxy::host::RealWiimoteConnection real_connection{};
        const auto until_tick =
            std::chrono::duration_cast<std::chrono::milliseconds>(next - Clock::now()).count();
        // Not playing with it: nothing to do until a report or a connection arrives.
        const galaxy::host::RealWiimoteEvent event = galaxy::host::real_wiimote_wait(
            real ? static_cast<uint32_t>(std::clamp<long long>(until_tick, 0, 10)) : 3600000u, real_report, real_size,
            real_connection);
        const bool wii_remote_mode = galaxy::is_wii_remote_mode(galaxy::get_runtime_input_mode_state().mode);
        if (event == galaxy::host::RealWiimoteEvent::Connected) {
            remote = real_connection;
            gRemoteMotion.restart();
            gRemoteConnected.store(true, std::memory_order_relaxed);
            reader.connect(real_connection.eeprom, real_connection.extension_calibration, real_connection.nunchuk,
                           real_connection.motion_plus
                               ? std::span<const uint8_t>(real_connection.motion_plus_calibration)
                               : std::span<const uint8_t>());
            motion_pointer.reset();
            galaxy::host::real_wiimote_set_report(real_connection.nunchuk ? 0x37 : 0x33);
            if (real) {
                gInputNunchuk.store(real_connection.nunchuk ? 1u : 0u, std::memory_order_relaxed);
                gInputBattery.store(real_connection.battery, std::memory_order_relaxed);
            } else if (wii_remote_mode) {
                use_remote(true);
            }
            continue;
        }
        if (event == galaxy::host::RealWiimoteEvent::Disconnected) {
            use_remote(false);
            remote.reset();
            gRemoteMotion.restart();
            gRemoteConnected.store(false, std::memory_order_relaxed);
            continue;
        }
        if (event == galaxy::host::RealWiimoteEvent::Battery) {
            if (remote.has_value()) remote->battery = real_connection.battery;
            if (real) gInputBattery.store(real_connection.battery, std::memory_order_relaxed);
            continue;
        }
        if (event == galaxy::host::RealWiimoteEvent::Report) {
            const std::span<const uint8_t> bytes(real_report.data(), real_size);
            if (!real && (wii_remote_mode || galaxy::host::real_wiimote_buttons_held(bytes))) use_remote(true);
            galaxy::input::PlayerInput input{};
            galaxy::input::wiimote::MotionRates rates;
            if (real && reader.read(bytes, input, &rates)) {
                // The MotionPlus on (the motion pointer mode): the pointer is its, 2 recenters it.
                if (remote.has_value() && remote->motion_plus) {
                    const auto now_us = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());
                    motion_pointer.apply(input, rates, now_us);
                }
                gRemoteMotion.add(input);
            }
            continue;
        }
        if (!real || Clock::now() < next) {
            continue;
        }
        next += period;
        const std::lock_guard<std::mutex> lock(gInputSampleLock);
        (void)controls_input();  // for the device last used, and the settings menu
        // Another device used (in Auto): back to the keyboard, mouse and controllers, with this sample.
        if (!galaxy::is_wii_remote_mode(galaxy::get_runtime_input_mode_state().mode) &&
            galaxy::host::last_input_device() != device_when_real) {
            use_remote(false);
        }
    }
#endif
}
#endif

#if defined(NEBULA_HOST_RENDERER)
#include "galaxy/wiimote_speaker.h"
#endif

// The remote speaker's sound, player 1's (6 kHz blocks): the real remote's own speaker plays it while that remote is in
// use and its speaker took its setup (RC12); otherwise the audio output mixes it at the speaker gain.
void svc_speaker_samples(void*, uint32_t player, const int16_t* samples, uint32_t count) {
#if defined(NEBULA_HOST_RENDERER)
    if (samples == nullptr) return;
    const std::span<const std::int16_t> sound(samples, count);
#if defined(NEBULA_REAL_WIIMOTE)
    if (galaxy::audio::remote_speaker_sink(player, galaxy::host::real_wiimote_in_use(), galaxy::host::real_wiimote_speaker_ready()) ==
        galaxy::audio::RemoteSpeakerSink::Remote) {
        galaxy::host::real_wiimote_speaker_push(sound);
        return;
    }
#endif
    if (player == 0u) {
        galaxy::input::speaker::game_speaker().push(sound, 6000u);
    }
#else
    (void)player, (void)samples, (void)count;
#endif
}

// The game's sound (native_audio.h), on its audio thread. Headless, nothing is mixed.
void svc_audio_setup(void*, NebulaVoice* voices, uint32_t count, const NebulaEffectLine* effects) {
#if defined(NEBULA_HOST_RENDERER)
    const HostWait waiting("opening the sound device");
    gAudio->setup(voices, count, effects, !deterministic_mode());
#else
    (void)voices, (void)count, (void)effects;
#endif
}

void svc_audio_grow(void*, NebulaVoice* voices, uint32_t count) {
#if defined(NEBULA_HOST_RENDERER)
    gAudio->grow(voices, count);
#else
    (void)voices, (void)count;
#endif
}

void svc_audio_mix(void*, float gain, uint32_t used) {
#if defined(NEBULA_HOST_RENDERER)
    gAudio->mix(gain, used);
#else
    (void)gain;
    (void)used;
#endif
    gSoundSubframes.fetch_add(1, std::memory_order_relaxed);
}

void svc_audio_frame(void*) {
    if (::galaxy::diagnosing(::galaxy::kDiagnoseFileReads)) {
        std::fprintf(stderr, "[read] sound frame %llu at frame %llu\n", static_cast<unsigned long long>(gSoundBlocks.load(std::memory_order_relaxed)),
                     static_cast<unsigned long long>(gDeterministicFrames.load(std::memory_order_relaxed)));
    }
#if defined(NEBULA_HOST_RENDERER)
    gAudio->frame();
#endif
}

void svc_movie_audio_open(void*, uint32_t rate, uint32_t mono) {
#if defined(NEBULA_HOST_RENDERER)
    gAudio->movie_audio_open(rate, mono != 0u);
#else
    (void)rate, (void)mono;
#endif
}

// The movie's sound: headless, every frame is taken and dropped.
int svc_movie_audio(void*, const void* record, uint32_t size) {
#if defined(NEBULA_HOST_RENDERER)
    gLastMovieMs.store(steady_ms(), std::memory_order_relaxed);  // a cutscene is playing (power_policy.h)
    return gAudio->movie_audio(record, size);
#else
    (void)record, (void)size;
    return 1;
#endif
}

double svc_movie_audio_position(void*) {
#if defined(NEBULA_HOST_RENDERER)
    return gAudio->movie_audio_position();
#else
    return 0.0;
#endif
}

void svc_movie_audio_gain(void*, float gain, uint32_t milliseconds) {
#if defined(NEBULA_HOST_RENDERER)
    gAudio->movie_audio_gain(gain, milliseconds);
#else
    (void)gain, (void)milliseconds;
#endif
}

void svc_movie_audio_control(void*, uint32_t what) {
#if defined(NEBULA_HOST_RENDERER)
    gAudio->movie_audio_control(what);
#else
    (void)what;
#endif
}

void svc_audio_control(void*, uint32_t what, uint32_t value) {
    if (::galaxy::diagnosing(::galaxy::kDiagnoseFileReads)) {
        std::fprintf(stderr, "[read] sound clock %u at frame %llu\n", what, static_cast<unsigned long long>(gDeterministicFrames.load()));
    }
    {
        std::lock_guard<std::mutex> lock(gSoundClockLock);
        if (what == NEBULA_AUDIO_START) {
            gSoundClockRunning = true;
            gSoundTicksPerSecond = value;
        } else if (what == NEBULA_AUDIO_STOP) {
            gSoundClockRunning = false;
        }
        gSoundClockWake.notify_one();
    }
#if defined(NEBULA_HOST_RENDERER)
    if (what == NEBULA_AUDIO_START) {
        const HostWait waiting("starting the sound device");
        gAudio->start(audio_frame_tick);
    } else if (what == NEBULA_AUDIO_STOP) {
        gAudio->stop();
    }
#endif
}

#if defined(NEBULA_HOST_RENDERER)
// The achievements' events for other programs (achievement_hook.h, docs/achievements-hook.md): --achievement-hook and
// the host extensions that take them. None in a test run (a hidden, timed or start-check
// start, or one with extensions that take none), during a benchmark (dropped) or under the HDR calibration (held).
void start_achievement_hook() {
    const galaxy::LaunchArgs& args = galaxy::launch_args();
    const std::string& spec = args.achievement_hook;
    const bool extensions = galaxy::extensions::takes_achievements();
    if (spec.empty() && !extensions) return;
    const bool test_run = args.started_hidden || args.timed || args.start_check != 0u || (!args.extensions.empty() && !extensions);
    if (test_run && !extensions) {
        log_line("achievements:", "hook: off in a test run");
        return;
    }
    std::optional<galaxy::achievement_hook::Target> target;
    if (!spec.empty()) {
        std::string error;
        target = galaxy::achievement_hook::parse(spec, error);
        if (!target) {
            const std::string line = "hook: " + spec + " is not taken: " + error;
            log_line("achievements:", line.c_str());
            if (!extensions) return;
        }
    }
    galaxy::achievement_hook::set_quiet([]() {
        if (galaxy::bench::running()) return galaxy::achievement_hook::Quiet::Drop;
        if (galaxy::ui::hdr_calibration::up_any_thread()) return galaxy::achievement_hook::Quiet::Hold;
        return galaxy::achievement_hook::Quiet::No;
    });
    if (extensions) {
        galaxy::achievement_hook::set_extension_sink(
            {galaxy::extensions::achievement_unlocked, galaxy::extensions::achievements_catalog});
    }
    galaxy::achievements::set_unlock_listener(galaxy::achievement_hook::unlocked);
    (void)galaxy::achievement_hook::start(target);
}

// ---- RecompLauncher's achievements (recomp_achievements.h, docs/using-nebula/recomplauncher.md).

std::string environment_of(const char* name) {
#if defined(_WIN32)
    char value[1100]{};
    const DWORD length = GetEnvironmentVariableA(name, value, sizeof value);
    return length < sizeof value ? std::string(value, length) : std::string();
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

// The mods' achievements as they are now, and which of them were unlocked before. Game thread.
void tell_recomp_mod_achievements() {
    if (!galaxy::recomp::running()) return;
    std::vector<galaxy::recomp::ModAchievement> list;
    std::vector<std::string> earlier;
    for (std::size_t i = 0; i < galaxy::mods::mod_achievement_count(); ++i) {
        const galaxy::mods::AchievementToAdd& one = *galaxy::mods::mod_achievement(i);
        const bool had = galaxy::achievements::unlocked(one.key);
        list.push_back({one.key, one.name, one.description, one.mod_name, one.hidden && !had});
        if (had) earlier.push_back(one.key);
    }
    if (list.empty()) return;
    galaxy::recomp::define_mods(list);
    static std::set<std::string> told;
    std::erase_if(earlier, [](const std::string& key) { return !told.insert(key).second; });
    galaxy::recomp::unlocked_earlier(earlier);
}

// A session only when the launcher named one (RL_SESSION; on Android the start's intent, --rl-session). A test run tells
// it nothing, unless NEBULA_RL_IN_TEST_RUNS=1 asks for it, and then as Casual. `changed`: why this start's unlocks cannot
// be Ranked, or empty.
void start_recomp_achievements(bool benchmark, std::string changed) {
    const galaxy::LaunchArgs& args = galaxy::launch_args();
    std::string session = args.rl_session.empty() ? environment_of("RL_SESSION") : args.rl_session;
    if (session.empty()) return;
    if (!galaxy::ordinary_start() || benchmark) {
        if (environment_of("NEBULA_RL_IN_TEST_RUNS") != "1") {
            log_line("achievements:", "RecompLauncher: nothing is told in a test run");
            return;
        }
        if (changed.empty()) changed = "A test run";
    }
    galaxy::recomp::Options options;
    options.session = std::move(session);
    options.version = NEBULA_VERSION;
    const fs::path folder = galaxy::runtime_settings_folder();
    if (!folder.empty()) options.mod_numbers = folder / "recomp_achievements_mods.tsv";
    options.casual = changed;
    for (const galaxy::recomp::Builtin& one : galaxy::recomp::builtins()) {
        if (galaxy::achievements::unlocked(one.id)) options.earlier.emplace_back(one.id);
    }
    if (!galaxy::recomp::start(std::move(options))) {
        log_line("achievements:", "RecompLauncher: its session's name is not one Nebula connects to");
        return;
    }
    // One listener for both: the hook takes its events as before (nothing when it does not run).
    galaxy::achievements::set_unlock_listener([](std::string_view id, std::string_view when) {
        galaxy::achievement_hook::unlocked(id, when);
        galaxy::recomp::unlocked(id);
    });
    const std::string line = changed.empty() ? "RecompLauncher session" : "RecompLauncher session, Casual: " + changed;
    log_line("achievements:", line.c_str());
}

// Why the unlocks of this start cannot be Ranked, or empty: what on the command line or among the mods changes play.
std::string changed_play(bool module_given) {
    const galaxy::LaunchArgs& args = galaxy::launch_args();
    if (args.dev_mode || !args.mod_dev.empty() || !args.mandatory_mods.empty()) return "Developer options";
    for (const galaxy::mods::ModInfo& mod : galaxy::mods::session_mods().started_with) {
        if (mod.enabled && !galaxy::mods::built_in(mod)) return "Mods are on";
    }
#if !defined(__ANDROID__) && !defined(__APPLE__)
    if (module_given) return "Another game module";  // Android's and Apple's own starts name theirs
#else
    (void)module_given;
#endif
    return {};
}

// RetroAchievements: the player's choice read; it connects only when the player turned it on, and never in a test run
// (a hidden, timed or start-check start, one with extensions, a benchmark).
void start_retro_achievements(const std::string& disc_id, const fs::path& pak) {
    const galaxy::LaunchArgs& args = galaxy::launch_args();
    galaxy::retro::Config config;
    config.folder = galaxy::runtime_settings_folder();
    config.disc_id = disc_id;
    config.pak = pak;
#if defined(_WIN32)
    config.user_agent = "Nebula/" NEBULA_VERSION " (Windows)";
#elif defined(__ANDROID__)
    config.user_agent = "Nebula/" NEBULA_VERSION " (Android)";
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    config.user_agent = "Nebula/" NEBULA_VERSION " (iOS)";
#elif defined(__APPLE__)
    config.user_agent = "Nebula/" NEBULA_VERSION " (macOS)";
#else
    config.user_agent = "Nebula/" NEBULA_VERSION " (Linux)";
#endif
    config.test_run = args.started_hidden || args.timed || args.start_check != 0u || !args.extensions.empty() ||
                      galaxy::bench::running();
    config.log = [](const std::string& line) { log_line("achievements:", line.c_str()); };
    galaxy::retro::configure(std::move(config));
}

// The benchmark in the running game (bench::Options::here), from the settings menu's Run benchmark or the home screen's
// Benchmark: the game goes back to its title for it (NEBULA_HOME_MENU_RESET) and again at its end, then the settings
// menu opens on its result. It measures the built-in stages as the player plays them, and nothing else: no probe, and no
// benchmark.tsv that may lie beside the pak.
std::filesystem::path gPakFolder;
bool start_benchmark_here() {
    // A mod's live pause holds: the benchmark would measure a game the mod keeps playing (luma_system.h set_live_pause).
    if (galaxy::live_pause::active()) {
        log_line("host:", "a mod's live pause holds: the benchmark does not start");
        return false;
    }
    galaxy::bench::Options options;
    options.pak_folder = gPakFolder;
    options.here = true;
    options.mode = galaxy::bench::TestMode::AsPlayed;
    options.probes = false;
    options.stage_file = false;
    options.mods_loaded = !galaxy::mods::session_mods().active.empty();
    options.ended = [](const std::filesystem::path& result) {
        log_line("host:", "the benchmark ended: its results open at the title");
        {
            const std::lock_guard<std::mutex> lock(gResultsMutex);
            gResultsPending = result;
        }
        gResultsWaiting.store(true, std::memory_order_release);
    };
    if (!galaxy::bench::start(options)) return false;
    log_line("host:", "the benchmark runs in the game");
    return true;
}
#endif

#if defined(NEBULA_UPDATE_CHECK)
bool gUpdateOffered = false;  // the game thread's (svc_home_menu): the notice was shown this session, there or at the title
#endif

int svc_home_menu(void*, uint32_t what, uint32_t value) {
#if defined(NEBULA_HOST_RENDERER)
    // Launcher mode's home screen is drawn as this menu while the HOME Menu itself is closed.
    const bool launcher = galaxy::ui::launcher_visible() && !galaxy::render::home_menu_visible();
    switch (what) {
    case NEBULA_HOME_MENU_LAUNCHER_OPEN: {
        const bool opened = galaxy::ui::launcher_open();
#if defined(NEBULA_UPDATE_CHECK)
        // The screen at once: the check's answer, if it is not here yet, is offered when it comes (LAUNCHER_POLL); the
        // game thread never waits on the network (P-307).
        if (opened) {
            if (const std::optional<galaxy::update::Release> release = galaxy::update::poll()) {
                galaxy::ui::launcher_offer_update(release->version, release->notes, galaxy::update::can_install());
                gUpdateOffered = true;
            }
        }
#endif
        return opened ? 1 : 0;
    }
    case NEBULA_HOME_MENU_LAUNCHER_NOTICE: {
#if defined(NEBULA_UPDATE_CHECK)
        // The check started with the game (Check for updates at start): its answer, once a session, never waited for.
        // Not again after the home screen's notice: Later there holds until the next start too.
        if (gUpdateOffered || galaxy::bench::running()) return 0;
        const std::optional<galaxy::update::Release> release = galaxy::update::poll();
        if (!release) return 0;
        galaxy::ui::launcher_offer_update(release->version, release->notes, galaxy::update::can_install());
        gUpdateOffered = true;
        return galaxy::ui::launcher_open_notice() ? 1 : 0;
#else
        return 0;
#endif
    }
    case NEBULA_HOME_MENU_LAUNCHER_POLL:
#if defined(NEBULA_UPDATE_CHECK)
        // An answer that came after the screen opened (never waits).
        if (!gUpdateOffered && galaxy::ui::launcher_visible()) {
            if (const std::optional<galaxy::update::Release> release = galaxy::update::poll()) {
                galaxy::ui::launcher_offer_update(release->version, release->notes, galaxy::update::can_install());
                gUpdateOffered = true;
            }
        }
#if !defined(_WIN32)
        // The notice's Update on Linux and macOS: the update downloads and installs behind the game, which goes on as
        // for Play; the System page shows its progress and restarts into it. (On Windows Nebula Setup installs it once
        // the game has left: svc_app_exit.)
        if (galaxy::ui::launcher_poll() == galaxy::ui::LauncherModel::kChoiceUpdate) {
            if (const std::optional<galaxy::update::Release> release = galaxy::update::poll()) {
                if (!galaxy::update::start_install(*release)) log_line("host:", "the update could not start");
            }
            return galaxy::ui::LauncherModel::kChoicePlay;
        }
#endif
#endif
        // The home screen's Benchmark: the game goes on as for Play and the run takes it back to its title.
        if (galaxy::ui::launcher_poll() == galaxy::ui::LauncherModel::kChoiceBenchmark) {
            if (!start_benchmark_here()) log_line("host:", "the benchmark could not start");
            return galaxy::ui::LauncherModel::kChoicePlay;
        }
        return galaxy::ui::launcher_poll();
    case NEBULA_HOME_MENU_LAUNCHER_TEXT:
        return static_cast<int>(galaxy::ui::launcher_text(value >> 16, value & 0xFFFFu));
    case NEBULA_HOME_MENU_RESET:
        switch (galaxy::bench::take_reset()) {
        case galaxy::bench::Reset::Fade:
            return NEBULA_HOME_RESET_FADE;
        case galaxy::bench::Reset::Black:
            return NEBULA_HOME_RESET_BLACK;
        case galaxy::bench::Reset::None:
            break;
        }
        return NEBULA_HOME_RESET_NONE;
    case NEBULA_HOME_MENU_RESET_DONE:
        galaxy::bench::reset_done();
        return 0;
    default:
        break;
    }
    if (launcher && (what == NEBULA_HOME_MENU_VIEW || what == NEBULA_HOME_MENU_POINT || what == NEBULA_HOME_MENU_CHOOSE)) {
        if (what == NEBULA_HOME_MENU_POINT) {
            galaxy::ui::launcher_point(value);
        } else if (what == NEBULA_HOME_MENU_CHOOSE) {
            galaxy::ui::launcher_choose(value);
        }
        return what == NEBULA_HOME_MENU_VIEW ? galaxy::ui::launcher_view() : 0;
    }
    switch (what) {
    case NEBULA_HOME_MENU_OPEN:
        galaxy::render::home_menu_open();
        return 0;
    case NEBULA_HOME_MENU_POLL:
        return galaxy::render::home_menu_poll();
    case NEBULA_HOME_MENU_CLOSE:
        galaxy::render::home_menu_close();
        return 0;
    case NEBULA_HOME_MENU_VIEW:
        return galaxy::render::home_menu_view();
    case NEBULA_HOME_MENU_POINT:
        galaxy::render::home_menu_point(value);
        return 0;
    case NEBULA_HOME_MENU_CHOOSE:
        galaxy::render::home_menu_choose(value);
        return 0;
    default:
        return 0;
    }
#else
    (void)value;
    return what == NEBULA_HOME_MENU_VIEW ? -1 : 0;  // headless: the menu closes at once
#endif
}

// Set when an extension asks the game to end (extension_quit): the main loop closes the game.
std::atomic<bool> gTourDone{false};
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
HANDLE gHostWake = nullptr;
#endif

// What the host gives its extensions (nebula_host_extension.h).
void extension_log(void*, const char* line) {
    log_line("extension:", line);
}
void extension_quit(void*) {
    gTourDone.store(true, std::memory_order_relaxed);
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
    if (gHostWake != nullptr) {
        SetEvent(gHostWake);
    }
#endif
}
#if defined(NEBULA_HOST_RENDERER)
void extension_menu_key(void*, uint32_t key) {
    // An open text request takes the editing keys first, as the window's keyboard gives them to it.
    if (galaxy::luma_input::text_open()) {
        using galaxy::luma_input::TextKey;
        switch (key) {
        case NEBULA_EXT_KEY_ENTER: galaxy::luma_input::text_key(TextKey::Enter); return;
        case NEBULA_EXT_KEY_ESCAPE: galaxy::luma_input::text_key(TextKey::Escape); return;
        case NEBULA_EXT_KEY_BACKSPACE: galaxy::luma_input::text_key(TextKey::Backspace); return;
        case NEBULA_EXT_KEY_LEFT: galaxy::luma_input::text_key(TextKey::Left); return;
        case NEBULA_EXT_KEY_RIGHT: galaxy::luma_input::text_key(TextKey::Right); return;
        default: break;
        }
    }
    static constexpr int kKeys[] = {0,         VK_UP,  VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN,
                                    VK_ESCAPE, VK_TAB, VK_BACK, VK_SPACE, VK_F1, VK_HOME, VK_F2};
    if (key == 0u || key >= std::size(kKeys)) {
        return;
    }
    const std::uint64_t done = galaxy::render::native_settings_window_keys_done();
    galaxy::render::native_settings_post_keyboard_key(static_cast<std::uintptr_t>(kKeys[key]));
    if (!deterministic_mode()) {
        return;
    }
    // The window's own thread takes the key a moment later. With fixed steps the game runs on meanwhile, so the step at
    // which the menu answers would be whatever step was running then: on a Mac whose main thread macOS held for a second
    // after the start (an accessibility client loads its bundles there), hundreds of steps late. The step waits for the
    // key to be taken, bounded as a resize's wait is (extension_resize_window).
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (galaxy::render::native_settings_window_keys_done() == done) {
        if (std::chrono::steady_clock::now() >= until) {
            std::fprintf(stderr, "[settings] the window's thread did not take a test's key within 2 s: the menu answers when it does\n");
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
uint32_t extension_menu_open(void*) {
    if (galaxy::render::home_menu_visible()) {
        return NEBULA_EXT_MENU_HOME;
    }
    return galaxy::render::native_settings_overlay_visible() ? NEBULA_EXT_MENU_SETTINGS : NEBULA_EXT_MENU_NONE;
}
void extension_open_settings(void*, uint32_t page) {
    galaxy::render::host_window::open_native_settings(page);
}
uint32_t extension_choose_settings_row(void*, const char* label) {
    return label != nullptr && galaxy::render::host_window::choose_native_settings_row(label) ? 1u : 0u;
}
uint32_t extension_menu_step(void*, const char* step, char* shown, uint32_t size) {
    const galaxy::ui::MenuStepAnswer answer = galaxy::ui::menu_step(step != nullptr ? step : "");
    if (shown != nullptr && size != 0u) {
        // Cut between characters: what is cut is one line of a test's reason.
        std::size_t length = std::min<std::size_t>(answer.shown.size(), size - 1u);
        while (length > 0u && length < answer.shown.size() && (static_cast<unsigned char>(answer.shown[length]) & 0xC0u) == 0x80u) --length;
        std::memcpy(shown, answer.shown.data(), length);
        shown[length] = '\0';
    }
    return static_cast<uint32_t>(answer.result);
}
// A test's pointer on a mod's window or second screen. A game that opened none has no such output.
void extension_display_event(void*, const NebulaOutputEvent* event) {
    if (event != nullptr && galaxy::display::outputs().any()) {
        galaxy::display::outputs().inject(*event);
    }
}

void extension_resize_window(void*, uint32_t width, uint32_t height) {
    galaxy::render::host_window::resize_window_client(width, height);
    if (!deterministic_mode()) {
        return;
    }
    // The window's own thread sizes it a moment later. With fixed steps the game runs on meanwhile, so the step at
    // which it sees the new shape (the aspect latch after this step) would be whatever step was running then: two runs
    // would differ. The step waits for the size, bounded so a window the system will not size never holds the game.
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (;;) {
        const auto client = galaxy::render::current_host_client_extent();
        if (client.width == static_cast<int>(width) && client.height == static_cast<int>(height)) {
            return;
        }
        if (std::chrono::steady_clock::now() >= until) {
            std::fprintf(stderr, "[window] not %ux%u within 2 s (it is %dx%d): the shape is latched when it comes\n",
                         width, height, client.width, client.height);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
void extension_lose_gpu_device(void*) {
    galaxy::render::lose_gpu_device();
}
// The harness's text step: the code points SDL's text input hands its host (the Win32 window's WM_CHAR feeds each of
// them to the same text_char).
void extension_type_text(void*, const char* utf8) {
    galaxy::luma_input::text_utf8(utf8);
}
#endif

void extension_take_out_mod(void*, const char* mod_id) {
    if (mod_id != nullptr) {
        galaxy::mods::take_out(mod_id);
    }
}

void extension_reload_mod(void*, const char* mod_id) {
    if (mod_id != nullptr) {
        galaxy::mods::reload(mod_id);
    }
}

// The Mods page's FORGET (native_settings.cpp) for an id its REMOVED MODS line lists, and only then.
void extension_forget_mod(void*, const char* mod_id) {
    if (mod_id == nullptr) {
        return;
    }
    std::vector<galaxy::luma_mods::KeptMod> kept;
    galaxy::luma_mods::kept(kept);
    const bool listed = std::any_of(kept.begin(), kept.end(),
                                    [mod_id](const galaxy::luma_mods::KeptMod& row) { return row.id == mod_id; });
    if (!listed) {
        log_line("mods:", (std::string(mod_id) + " is not on the REMOVED MODS line: nothing to forget").c_str());
        return;
    }
    galaxy::luma_mods::forget(mod_id);
}

void attach_extensions() {
    const std::vector<fs::path>& files = ::galaxy::launch_args().extensions;
    if (files.empty()) {
        return;
    }
    static NebulaHostForExtension host{};
    host.version = NEBULA_HOST_EXTENSION_VERSION;
    host.size = sizeof(host);
    host.log = extension_log;
    host.quit = extension_quit;
    host.take_out_mod = extension_take_out_mod;
    host.reload_mod = extension_reload_mod;
    host.forget_mod = extension_forget_mod;
    host.started_again = ::galaxy::launch_args().started_again;
#if defined(NEBULA_HOST_RENDERER)
    host.menu_key = extension_menu_key;
    host.menu_open = extension_menu_open;
    host.open_settings = extension_open_settings;
    host.choose_settings_row = extension_choose_settings_row;
    host.menu_step = extension_menu_step;
    host.resize_window = extension_resize_window;
    host.display_event = extension_display_event;
    host.lose_gpu_device = extension_lose_gpu_device;
    host.type_text = extension_type_text;
#endif
    std::string error;
    if (!galaxy::extensions::attach(files, host, error)) {
        die("--extension %s", error.c_str());
    }
    log_line("host:", (std::to_string(files.size()) + " extension(s) attached").c_str());
}

// The settings' galaxy select (its ADVANCED page): a travel the player asked for, through the game's own stage change,
// and the Grand Stars with the Observatory they power.
int svc_galaxy_travel(void*, char* stage, uint32_t capacity, int32_t* star) {
#if defined(NEBULA_HOST_RENDERER)
    if (galaxy::bench::running()) return galaxy::bench::scene_frame(gSceneStage, stage, capacity, star);
    std::size_t index = 0u;
    std::uint32_t chosen = 0u;
    if (galaxy::render::take_galaxy_travel(index, chosen)) {
        std::snprintf(stage, capacity, "%s", galaxy::render::kGalaxyStages[index].id);
        *star = static_cast<int32_t>(chosen);
        return NEBULA_GALAXY_TRAVEL_STAGE;
    }
    if (galaxy::render::take_grand_stars()) {
        std::snprintf(stage, capacity, "%s", galaxy::render::kObservatoryId);
        *star = 6;
        return NEBULA_GALAXY_TRAVEL_GRAND_STARS;
    }
#else
    (void)stage;
    (void)capacity;
    (void)star;
#endif
    return NEBULA_GALAXY_TRAVEL_NONE;
}

// A restart starts this executable again with the same arguments (the game's boot); the
// other power events close the game.
// Every way out of the game: pending saves written (bounded: a dead drive does not hold the game; past each slice the
// player chooses to wait on or quit, ask_wait_for_save), counters flushed.
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER)
// One game per settings folder, so two never write the same saves. A second start brings the first's window forward and
// ends. Test runs have their own folders, so they run side by side.
HANDLE gOneGame = nullptr;

bool one_game_at_a_time() {
    std::wstring name = L"Local\\NebulaGame-";
    for (const wchar_t c : galaxy::runtime_settings_folder().wstring()) {
        name += c == L'\\' || c == L':' ? L'_' : c;
    }
    gOneGame = CreateMutexW(nullptr, TRUE, name.c_str());
    // The folder's key: the first game's window carries it, and a second start finds that window by it.
    std::uint64_t key = 1469598103934665603ull;
    for (const wchar_t c : name) {
        key = (key ^ static_cast<std::uint64_t>(c)) * 1099511628211ull;
    }
    galaxy::render::host_window::set_instance_key(key != 0u ? key : 1u);
    if (gOneGame == nullptr || GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    log_line("host:", "the game is already running");
    // Up to 3 s: the first start may be opening its window still.
    // Files it was started to import (Open with, --import) go to the running game, which imports them.
    if (!galaxy::render::host_window::show_existing_instance(key != 0u ? key : 1u, 3000u, galaxy::launch_args().imports)) {
        log_line("host:", "the running game has no window to bring forward");
    }
    return true;
}

#elif defined(NEBULA_HOST_SDL) && !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
// The same on Linux and macOS (one_game.h).
bool one_game_at_a_time() {
    using galaxy::one_game::Start;
    const Start start = galaxy::one_game::take(galaxy::runtime_settings_folder(), galaxy::launch_args().imports, std::chrono::seconds(3));
    if (start == Start::kFirst) return false;
    log_line("host:", "the game is already running");
    if (start == Start::kNotTaken) log_line("host:", "the running game did not answer: what this start was to open is not opened");
    return true;
}

#endif

// Whether finish_and_exit(true) starts the game again on this host (Windows: a new process; Android: the activity's
// restartGame; Linux and macOS: an exec of the running executable). Where it does not (an iOS app), it only ends the
// game, so a caller that would start again goes on instead.
constexpr bool kHostStartsAgain =
#if defined(__APPLE__) && TARGET_OS_IPHONE
    false;
#else
    true;
#endif
#if defined(_WIN32)
// A process's creation time as one number (FILETIME), 0 when it cannot be read.
unsigned long long creation_of(HANDLE process) {
    FILETIME made{}, ended{}, kernel{}, user{};
    if (!GetProcessTimes(process, &made, &ended, &kernel, &user)) return 0;
    return (static_cast<unsigned long long>(made.dwHighDateTime) << 32u) | made.dwLowDateTime;
}

// The hand-over's event, named for the old process's id and creation time: only the process it started finds it.
std::wstring hand_over_event_name(unsigned long pid, unsigned long long created) {
    return L"Local\\NebulaHandOver-" + std::to_wstring(pid) + L"-" + std::to_wstring(created);
}

// The hand-over of a start-again, the old process's half (finish_and_exit, after the new process is started; saves,
// settings, records and the log are out by then). The new process needs this one's files, not its end: ending a
// process with a renderer takes the system seconds to a minute (its device, its memory), which a player would wait.
// So every other thread is stopped (as the end would stop them, only now), the files the new process's cook replaces
// are let go, the event says so, and the process ends.
// The cook and the store need these of the mods folder's .cooked (read from the code): mods.pak (the store's overlay:
// its file, its mapping, its view, and views given out by map_private), mods.plan, mods.signature, mods.facts,
// mods.left_out, built.shaders, mods.sources, validate, code-layers and its restart file. All but mods.pak are read or
// written whole and closed, so only mods.pak is held: the store lets go of its handles and every view of a file under
// .cooked is unmapped. The running copies of the mods' libraries (.cooked/code/<process>-<n>) stay: the new process
// makes its own. Elsewhere: game.pak (read-shared both ways), mods.ini and the settings (written whole, atomically),
// the shader cache (read whole at the start, replaced atomically), the Vulkan compile journal (its handle closed once
// mapped), the saves (waited for before the hand-over), the log and a test's audio file (opened sharing reads and
// writes): none is held so the new process cannot open it.
// The new process is started first and the files let go after: once the threads are stopped only system calls that
// take no lock of the process's run (one of them may hold the heap's lock or the C runtime's), and starting a process,
// naming a mapped file (GetMappedFileNameW) or writing the log are not those. So the .cooked views are found and every
// mapped view counted before the stop; after it they are unmapped, and so is any view mapped in between (unnamed: the
// process ends next). A backstop thread, left running, sets the event and ends the process after 5 s, should a call
// here still wait on a stopped thread: a process left behind would hold the files and its window.
constexpr DWORD kHandOverBackstopMs = 5000;
constexpr size_t kHandOverViews = 1024;

DWORD WINAPI hand_over_backstop(void* event) {
    Sleep(kHandOverBackstopMs);
    SetEvent(static_cast<HANDLE>(event));
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

void hand_over(HANDLE event, const std::wstring& cooked) {
    log_line("host:", "ending: the new process takes over");
    galaxy::whole_lines::flush();
    // Before the stop: every mapped view's base, and those of files under .cooked, by the path the system names them
    // with (\Device\...\mods\.cooked\...): the folder's path past its drive is found in it, letters in any case.
    static const void* mapped[kHandOverViews];
    static const void* cooked_views[kHandOverViews];
    size_t mapped_count = 0;
    size_t cooked_count = 0;
    const wchar_t* const tail = cooked.size() > 2u && cooked[1] == L':' ? cooked.c_str() + 2 : cooked.c_str();
    const size_t tail_length = std::wcslen(tail);
    static wchar_t name[MAX_PATH * 2];
    MEMORY_BASIC_INFORMATION region{};
    for (const char* at = nullptr; VirtualQuery(at, &region, sizeof(region)) == sizeof(region);
         at = static_cast<const char*>(region.BaseAddress) + region.RegionSize) {
        if (region.Type != MEM_MAPPED || region.AllocationBase != region.BaseAddress) continue;
        if (mapped_count < kHandOverViews) mapped[mapped_count++] = region.BaseAddress;
        if (tail_length == 0u || cooked_count == kHandOverViews) continue;
        const DWORD length = GetMappedFileNameW(GetCurrentProcess(), region.BaseAddress, name, MAX_PATH * 2);
        for (DWORD i = 0; length >= tail_length && i + tail_length <= length; i++) {
            if (_wcsnicmp(name + i, tail, tail_length) == 0) {
                cooked_views[cooked_count++] = region.BaseAddress;
                break;
            }
        }
    }
    DWORD backstop_id = 0;
    const HANDLE backstop = CreateThread(nullptr, 64 * 1024, hand_over_backstop, event, 0, &backstop_id);
    const DWORD self = GetCurrentThreadId();
    const DWORD process = GetCurrentProcessId();
    // Twice: a thread the first pass missed may have started one. A thread stopped twice stays stopped.
    for (int pass = 0; pass < 2; pass++) {
        const HANDLE threads = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (threads == INVALID_HANDLE_VALUE) continue;
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Thread32First(threads, &entry); more; more = Thread32Next(threads, &entry)) {
            if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self ||
                (backstop != nullptr && entry.th32ThreadID == backstop_id)) {
                continue;
            }
            if (const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID)) {
                SuspendThread(thread);
                CloseHandle(thread);
            }
        }
        CloseHandle(threads);
    }
    gPak.store.let_go_of_files();
    for (size_t i = 0; i < cooked_count; i++) UnmapViewOfFile(cooked_views[i]);
    // A view mapped since the count: not named (see above), unmapped as it may be one of .cooked's. With more views
    // than the count holds, the rest are left (only .cooked's, named above, matter).
    if (mapped_count < kHandOverViews) {
        for (const char* at = nullptr; VirtualQuery(at, &region, sizeof(region)) == sizeof(region);
             at = static_cast<const char*>(region.BaseAddress) + region.RegionSize) {
            if (region.Type != MEM_MAPPED || region.AllocationBase != region.BaseAddress) continue;
            bool known = false;
            for (size_t i = 0; i < mapped_count && !known; i++) known = mapped[i] == region.BaseAddress;
            if (!known) UnmapViewOfFile(region.BaseAddress);
        }
    }
    if (event != nullptr) SetEvent(event);
}

// The new process's half: before it touches the mods folder it waits, at most 10 s, for the old one's event or its end,
// whichever comes first, and says how long in the log and as the harness fact host.handover_ms. The event is there
// however late this process starts: the old one gave it a handle of it when it started it. Without the event (an
// old process of before it) or past the bound, it waits for the old process to end instead, at most 60 s, said. Then a
// thread says when the old process ended. The id is checked against its creation time, so a process that took
// a freed id is never waited for.
void wait_for_hand_over() {
    const std::string& words = ::galaxy::launch_args().start_again_of;
    const size_t dash = words.find('-');
    if (dash == std::string::npos) return;
    unsigned long pid = 0;
    unsigned long long created = 0;
    try {
        pid = std::stoul(words.substr(0, dash));
        created = std::stoull(words.substr(dash + 1));
    } catch (const std::exception&) {
        return;
    }
    const auto began = std::chrono::steady_clock::now();
    const auto since = [&began] {
        return static_cast<long long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
    };
    HANDLE before = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (before != nullptr && creation_of(before) != created) {
        CloseHandle(before);
        before = nullptr;  // another process took the id: the old one has ended
    }
    const HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, hand_over_event_name(pid, created).c_str());
    DWORD came = WAIT_TIMEOUT;
    if (event != nullptr && before != nullptr) {
        const HANDLE either[2] = {event, before};
        came = WaitForMultipleObjects(2, either, FALSE, 10000);
    } else if (event != nullptr && WaitForSingleObject(event, 0) == WAIT_OBJECT_0) {
        came = WAIT_OBJECT_0;  // the old process handed over and has ended since (its event lives by this one's handle)
    }
    if (event != nullptr) CloseHandle(event);
    std::string said;
    if (came == WAIT_OBJECT_0) {
        said = "the process before it handed over its files after " + std::to_string(since()) + " ms";
    } else if (came == WAIT_OBJECT_0 + 1) {
        said = "the process before it ended without a hand-over after " + std::to_string(since()) + " ms";
    } else if (before != nullptr) {
        said = event == nullptr ? "no hand-over from the process before it; " : "the hand-over did not come within 10 s; ";
        said += WaitForSingleObject(before, 60000) == WAIT_OBJECT_0
                    ? "waited " + std::to_string(since()) + " ms for it to end"
                    : "it had not ended after 60 s; this one goes on";
    } else {
        said = "the process before it had ended";
    }
    const long long waited = since();
    log_line("host: started again:", said.c_str());
    galaxy::modlog::fact("host.handover_ms", std::to_string(waited));
    if (before == nullptr) return;
    // When the old process ended, from this one's start: the system's part of a start-again, said once it is known.
    const unsigned long long mine = creation_of(GetCurrentProcess());
    std::thread([before, mine] {
        if (WaitForSingleObject(before, 120000) == WAIT_OBJECT_0) {
            FILETIME made{}, ended{}, kernel{}, user{};
            if (GetProcessTimes(before, &made, &ended, &kernel, &user)) {
                const unsigned long long end = (static_cast<unsigned long long>(ended.dwHighDateTime) << 32u) | ended.dwLowDateTime;
                const long long ms = end > mine ? static_cast<long long>((end - mine) / 10000u) : 0;
                log_line("host: started again:", ("the process before it ended " + std::to_string(ms) +
                                                   " ms after this one started").c_str());
            }
        }
        CloseHandle(before);
    }).detach();
}
#endif

#if defined(_WIN32)
// A start-again's hand-over, set up before the new process starts (finish_and_exit).
HANDLE gHandOver = nullptr;
std::wstring gHandOverCooked;
// The program a start-again runs in this one's place: empty, this program (finish_and_exit); another renderer's
// program (start_again_on, renderer_restart_program).
std::wstring gStartAgainProgram;
// The output is the player's log file (logs/latest.log), not a caller's: a start-again opens its own.
bool gLogIsFile = false;
#endif

#if defined(_WIN32) && defined(_M_X64) && defined(NEBULA_HOST_RENDERER)
const char* renderer_title(galaxy::render::RendererKind kind) {
    switch (kind) {
    case galaxy::render::RendererKind::kD3D12: return "Direct3D 12";
    case galaxy::render::RendererKind::kD3D11: return "Direct3D 11";
    case galaxy::render::RendererKind::kVulkan: return "Vulkan";
    default: return "the automatic renderer";
    }
}

// The program of `kind` of this program's CPU level beside it (renderer_check.h renderer_program); empty, said in the
// log with `why`, when it is not there.
std::wstring program_of(galaxy::render::RendererKind kind, const char* why) {
    std::wstring path = galaxy::render::renderer_program(kind).wstring();
    if (path.empty()) {
        log_line((std::string("host: ") + renderer_title(kind) + " is wanted and its program is not beside the game:").c_str(), why);
    }
    return path;
}

// No card runs this program's renderer (render::found_no_device), known only once the start has chosen the game
// module and read the mods: the program of the next renderer down kRendererPreference that a card runs (the renderer
// check, else Direct3D 11) takes over as a start-again does (finish_and_exit), the new process waiting for this one's
// hand-over before it touches the mods folder. A renderer the settings chose that no card runs is forgotten, so the
// next start takes the automatic choice. Returns when there is no renderer to fall back to or its program is not here.
void start_again_on_another_renderer(const char* why) {
    using galaxy::render::RendererKind;
    const RendererKind failed = galaxy::render::running_renderer();
    const std::vector<galaxy::render::CardRenderers> cards = galaxy::render::check_renderers_now(15000u);
    galaxy::render::CardRenderers assumed;  // the check did not answer: Direct3D 11, as before the check
    assumed.set(RendererKind::kD3D11, galaxy::render::RendererRefusal::kNone);
    // The settings chose it: the renderers above it were never tried (fallback_renderer).
    const bool chosen = galaxy::render::next_start_renderer() == failed;
    const RendererKind next = galaxy::render::fallback_renderer(
        failed, cards.empty() ? assumed : galaxy::render::renderers_for(cards, {}), chosen);
    if (next == RendererKind::kAuto) {
        return;
    }
    std::wstring path = program_of(next, why);
    if (path.empty()) {
        return;
    }
    if (galaxy::render::next_start_renderer() == failed) {
        (void)galaxy::render::choose_next_start_renderer(RendererKind::kAuto);
    }
    log_line((std::string("host: ") + renderer_title(next) + " takes the start:").c_str(), why);
    gStartAgainProgram = std::move(path);
    finish_and_exit(true);
}

// The program a restart runs: where the player chose another renderer in this session (the settings' next-start
// renderer is not the one this start read), that renderer's program, or for the automatic choice the Direct3D 12
// program that makes it; else this program (empty).
std::wstring renderer_restart_program() {
    using galaxy::render::RendererKind;
    const RendererKind next = galaxy::render::next_start_renderer();
    if (::galaxy::launch_args().renderer != 0u ||
        static_cast<unsigned>(next) == galaxy::render::get_render_config().renderer) {
        return {};
    }
    const RendererKind program = next == RendererKind::kAuto ? RendererKind::kD3D12 : next;
    if (program == galaxy::render::running_renderer() && next != RendererKind::kAuto) {
        return {};
    }
    return program_of(program, "a restart with the renderer the settings chose");
}
#endif

#if defined(_WIN32) && defined(_M_X64) && defined(NEBULA_HOST_D3D12)
// The renderer the start was asked for (--renderer) or the settings chose, when it is not Direct3D 12: its program runs
// in this one's place before this one takes anything, the one-game lock, the log file, the safe start, the game
// module's choice, the mods folder and the window all its own (nebula_run_sibling: same command line, startup
// information, handles, environment and folder, in a job, waited for); this process ends with its exit code, so a
// caller sees one lifetime and one code. The other renderers' hosts have no hand-off, so the chain ends there. Returns
// when that program is not there, did not start, or was lost (ended by nebula_run_sibling: this one plays instead).
void hand_off_to(galaxy::render::RendererKind kind, const char* why) {
    const std::wstring path = program_of(kind, why);
    if (path.empty()) {
        return;
    }
    // This start took Dev Mode's session and its file is gone: the other program gets one of its own, or it would play
    // on the player's saves.
    const std::optional<fs::path> session = dev_session_for_sibling();
    if (!session) {
        log_line("dev mode:", "the session could not be handed on: this program plays");
        return;
    }
    const std::wstring more = session->empty() ? std::wstring() : L" --dev-session \"" + session->wstring() + L"\"";
    log_line((std::string("host: ") + renderer_title(kind) + " takes the start:").c_str(), why);
    galaxy::whole_lines::flush();
    unsigned long code = 1u;
    const int ran = nebula_run_sibling_adding(path.c_str(), more.c_str(), &code);
    if (!session->empty()) {
        std::error_code error;
        fs::remove(*session, error);  // taken by the other program, or left by one that did not start
    }
    if (!ran) {
        log_line((std::string("host: the ") + renderer_title(kind) + " program did not start or was lost (ended):").c_str(), why);
        return;
    }
    galaxy::whole_lines::flush();
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
}
#endif

// The exit's wait for a save in slices of this (the player asked after each), and at most this with no one to ask.
constexpr std::chrono::milliseconds kExitSaveSlice{5000};
constexpr std::chrono::milliseconds kExitSaveUnasked{30000};

// A save still being written at the exit (galaxy::saves::wait_at_exit): the player says whether to wait for it. Only a
// player's own start asks (a test's, a timed or a hidden run cannot); so does a host with no window to ask from.
galaxy::saves::ExitAnswer ask_wait_for_save() {
    using galaxy::saves::ExitAnswer;
    if (!galaxy::ordinary_start()) {
        return ExitAnswer::kCannotAsk;
    }
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER)
    const std::string language = crash_dialog_language();
    const std::wstring title = wide_of(galaxy::crash::translated("A save is still being written", language));
    const std::wstring text = wide_of(galaxy::crash::translated("Wait for it to finish? If the game quits now, the save before it is kept.", language));
    switch (MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_ICONWARNING | MB_YESNO | MB_SETFOREGROUND | MB_TOPMOST)) {
    case IDYES: return ExitAnswer::kWait;
    case IDNO: return ExitAnswer::kQuit;
    default: return ExitAnswer::kCannotAsk;
    }
#elif defined(NEBULA_HOST_SDL)
    const std::string language = galaxy::host_text_language();
    switch (galaxy::sdl::ask(std::string(galaxy::crash::translated("A save is still being written", language)).c_str(),
                             std::string(galaxy::crash::translated("Wait for it to finish? If the game quits now, the save before it is kept.", language)).c_str(),
                             std::string(galaxy::crash::translated("Wait", language)).c_str(),
                             std::string(galaxy::crash::translated("Quit", language)).c_str())) {
    case 1: return ExitAnswer::kWait;
    case 0: return ExitAnswer::kQuit;
    default: return ExitAnswer::kCannotAsk;
    }
#else
    return ExitAnswer::kCannotAsk;
#endif
}

[[noreturn]] void finish_and_exit(bool restart) {
    // One thread ends the game: the window's close and a start-again of the thread that prepares the mods' files may come together. The
    // first goes on (each of its waits is bounded), so a player's close is not followed by a new start; another thread waits for its end.
    static std::atomic<bool> ending{false};
    static thread_local bool ours = false;
    if (ending.exchange(true) && !ours) {
        for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    ours = true;
#if defined(_WIN32)
    game_profile::finish();
#endif
#if defined(NEBULA_HOST_RENDERER)
    if (galaxy::display::outputs().any()) {
        galaxy::display::outputs().close_all(500u);  // the mods' windows go before the game's
    }
    galaxy::bench::at_exit();  // a benchmark that did not finish writes its result as aborted
    // The process ends without the renderer's shutdown: the pictures handed to an extension (a test's) are taken from
    // the GPU and written first, as that shutdown would.
    // A player's screenshot goes the same way: copied from the card first where it is still there, then written.
    if ((galaxy::extensions::keeps_pictures() || galaxy::render::screenshot::copying()) &&
        !galaxy::render::finish_pictures(5000u)) {
        log_line("host:", "the pictures asked were not all written at exit");
#if defined(_WIN32)
        // The render thread did not answer: every thread's stack, as the stall watch writes them, so the call that
        // held it is named (ledger P-322).
        static wchar_t held[galaxy::crash::kCrashPathChars];
        DWORD held_error = 0;
        DWORD held_snapshot = 0;
        const galaxy::crash_watch::Result written = galaxy::crash_watch::write_dump(
            GetCurrentThreadId(), nullptr, dump_type_for(false), held, std::size(held), &held_error, &held_snapshot, 30000u,
            L"nebula-hang");
        char text[MAX_PATH + 160];
        std::snprintf(text, sizeof(text), "the render thread held at exit: %s %ls (0x%08lX, snapshot 0x%08lX)",
                      written == galaxy::crash_watch::Result::kWritten ? "every thread's stack in" : "no dump",
                      file_name_of(held), held_error, held_snapshot);
        log_line("host:", text);
#endif
    }
    // Waited for here, not on the render thread (a large picture takes seconds to write, and that thread is watched).
    if (!galaxy::render::screenshot::wait(std::chrono::seconds(30))) {
        log_line("host:", "a screenshot was still being written when the game ended");
    }
    // What was made since the start's set joins the pipeline cache here, for no shutdown writes it: before a restart's
    // new process reads the file. A driver that holds it is not waited for past 3 s.
    if (!galaxy::render::save_pipelines_at_exit(3000u)) {
        log_line("host:", "the pipeline cache was not written at exit: the next start makes the run's late pipelines again");
    }
#endif
#if defined(NEBULA_HOST_RENDERER)
    // --diagnostics pipelines: the pipelines this run created (tools/dev/site_pipelines.py merges them).
    if (::galaxy::diagnosing(::galaxy::kDiagnosePipelines)) {
        if (const fs::path folder = galaxy::nebula_diagnostics_directory(); !folder.empty()) {
            galaxy::render::registries().write_pipeline_list(
                folder / ("pipelines-" + std::to_string(galaxy::current_process_id()) + ".bin"));
        }
    }
#endif
    log_line("host:", restart ? "restart" : "the game ended");
    {
        // The saves on the worker end before the process does, however slow the drive (an SD card, a network folder):
        // a write cut off keeps the old file, and the player's latest progress would be lost without a word. A drive
        // that stopped answering does not hold the game: past each slice the player chooses to wait on or quit, and
        // with no one to ask the wait ends at kExitSaveUnasked (P-272).
        const auto wait_for = [](std::chrono::milliseconds slice) {
            std::unique_lock<std::mutex> lock(gSavesMutex);
            return gSavesDone.wait_for(lock, slice, [] { return gSavesPending.load(std::memory_order_acquire) == 0; });
        };
        bool waited = false;
        const auto ask = [&waited] {
            if (!waited) {
                log_line("host:", "waiting for a save to finish before the game ends");
                waited = true;
            }
            return ask_wait_for_save();
        };
        if (galaxy::saves::wait_at_exit(wait_for, ask, kExitSaveSlice, kExitSaveUnasked)) {
            if (waited) {
                log_line("host:", "the save finished");
            }
        } else {
            log_line("host:", "the game ended with a save still being written: the file it was replacing is kept");
        }
    }
#if defined(NEBULA_HOST_RENDERER)
    galaxy::achievements::flush();
    galaxy::retro::flush();
    galaxy::stats::flush();
    galaxy::recomp::shutdown(std::chrono::milliseconds(500));
    // The achievements' event stream: a listener that stopped reading is given up, never waited for (INST-03).
    if (!galaxy::achievement_hook::shutdown(std::chrono::milliseconds(500))) {
        log_line("host:", "the achievements' event stream did not end in 0.5 s: left to end by itself");
    }
    // RC9: the player's Discord status is cleared and its worker joined. The Windows exit is TerminateProcess, so the
    // presence's own exit handler never runs there; each pipe write is bounded at 2 s.
    if (!galaxy::discord::stop(std::chrono::milliseconds(2500))) {
        log_line("host:", "the Discord status did not clear in 2.5 s: left to end by itself");
    }
    galaxy::render::save_mod_option_writes();  // what a mod set of its options just before the end
    // The settings menu's threads: its save waited for (at most 5 s), its workers joined (P-306).
    galaxy::ui::finish_settings_threads(5000u);
#endif
    // The record of mods' numbers (services/mods.md 7), written off the game thread.
    galaxy::luma_mods::flush_ids(2000u);
    // The mods' file requests still queued (services/fs.md: a write is done even when the game ends after it).
    if (const std::size_t left = galaxy::luma_fs::finish(10000u); left != 0u) {
        log_line("host:", ("mods' file requests not done at the end: " + std::to_string(left)).c_str());
    }
    // The extensions' files complete (a test's sound dump); the start that takes over is told it is one, by its count.
    galaxy::extensions::ending(restart);
    if (restart) {
        // The new start counts this one (launch_args.h started_again; a later value wins).
        add_restart_argument("--started-again");
        add_restart_argument(std::to_string(::galaxy::launch_args().started_again + 1u));
        hand_on_dev_session();
    }
#if defined(NEBULA_UPDATE_CHECK)
    galaxy::update::finish();  // a check still running: its answer kept for the next start (at most its timeout)
#endif
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER)
    // Windows HDR the game turned on goes off again; a restart hands it to the next process (render/os_hdr.h).
    galaxy::render::os_hdr::finish(restart);
#endif
    write_module_counts();
    galaxy::whole_lines::flush();
#if defined(_WIN32)
    // A fault on another thread (a driver's or an overlay's thread no frame handled) is being reported: its report
    // ends the process (finish_crash_report, exit 4). Ended here instead, the dump would be cut short, the report
    // never written and a crashed run would end with exit 0 (R-011: an overlay's thread faulted at 3.2 s, the game
    // ended at 5.0 s mid-dump).
    if (gCrashing.load() != 0 && gCrashDone != nullptr) {
        log_line("host:", "the game ended while a fault is being reported: the report ends the process");
        galaxy::whole_lines::flush();
        WaitForSingleObject(gCrashDone, 90000);  // the dump (at most 30 s) and the report; the writer then ends it
        Sleep(10000);
        TerminateProcess(GetCurrentProcess(), 4);
        std::_Exit(4);
    }
    if (restart) {
#if defined(NEBULA_HOST_RENDERER)
        if (gOneGame != nullptr) {
            CloseHandle(gOneGame);  // the new process takes it
        }
#endif
#if defined(_M_X64) && defined(NEBULA_HOST_RENDERER)
        if (gStartAgainProgram.empty()) {
            gStartAgainProgram = renderer_restart_program();
        }
#endif
        const std::wstring path = gStartAgainProgram.empty() ? ::galaxy::windows::executable_path() : gStartAgainProgram;
        if (!path.empty()) {
            // The new process writes to this one's output and error, when it has them (a tool reading its log), and
            // inherits nothing else.
            HANDLE pass[2] = {};
            DWORD passed = 0;
            for (const DWORD which : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
                if (gLogIsFile) break;
                const HANDLE handle = GetStdHandle(which);
                if (handle == nullptr || handle == INVALID_HANDLE_VALUE || GetFileType(handle) == FILE_TYPE_UNKNOWN) continue;
                if (passed == 1u && pass[0] == handle) continue;
                if (SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) pass[passed++] = handle;
            }
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = sizeof(startup);
            if (::galaxy::launch_args().started_hidden) {
                // A hidden start (a test's) stays hidden: the new process reads it from its own start the same way.
                startup.StartupInfo.dwFlags |= STARTF_USESHOWWINDOW;
                startup.StartupInfo.wShowWindow = SW_HIDE;
            }
            std::vector<unsigned char> attributes;
            if (passed != 0u) {
                SIZE_T bytes = 0;
                InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
                attributes.resize(bytes);
                startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
                if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes) ||
                    !UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, passed * sizeof(HANDLE), nullptr, nullptr)) {
                    passed = 0;
                    startup.lpAttributeList = nullptr;
                } else {
                    startup.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
                    startup.StartupInfo.hStdInput = nullptr;
                    startup.StartupInfo.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
                    startup.StartupInfo.hStdError = GetStdHandle(STD_ERROR_HANDLE);
                }
            }
            PROCESS_INFORMATION process{};
            std::wstring command = GetCommandLineW();
            command += gRestartArguments;
#if defined(NEBULA_HOST_RENDERER)
            if (galaxy::render::native_settings_launch_imports_taken()) command += L" --imports-taken 1";
#endif
            // The new process waits for this one's hand-over before it touches the mods folder (wait_for_hand_over):
            // this one's id and creation time (--start-again-of, a later value wins), and the event named for them.
            if (const unsigned long long when = creation_of(GetCurrentProcess()); when != 0u) {
                command += L" --start-again-of " + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(when);
                gHandOver = CreateEventW(nullptr, TRUE, FALSE, hand_over_event_name(GetCurrentProcessId(), when).c_str());
                std::error_code whole;
                fs::path cooked = fs::absolute(galaxy::mods::mods_folder() / ".cooked", whole);
                if (!whole && !galaxy::mods::mods_folder().empty()) gHandOverCooked = cooked.make_preferred().wstring();
            }
            log_line("host:", "handing over to a new process");
            if (CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, passed != 0u ? TRUE : FALSE,
                               passed != 0u ? EXTENDED_STARTUPINFO_PRESENT : 0u, nullptr, nullptr, &startup.StartupInfo, &process)) {
                // The event lives while a handle of it does. This process ends soon after its hand-over, and a new one
                // slow to start (a busy machine: 600 ms before its main) then found no event and could not tell a
                // hand-over from an end without one. So the new process holds a handle of it from its first moment; it
                // finds the event by name as before, and the one handle stays unused until it ends.
                if (gHandOver != nullptr) {
                    HANDLE theirs = nullptr;
                    DuplicateHandle(GetCurrentProcess(), gHandOver, process.hProcess, &theirs, SYNCHRONIZE, FALSE, 0);
                }
                // Where crash reports go (--crash-dumps), `restarted` names the process that took over, so a tool
                // waiting for this one follows it: its id and its creation time (FILETIME as one number), so an id the
                // system gives again to another process later is never taken for it (crash_folder.h write_hand_over).
                if (const fs::path dumps = ::galaxy::launch_args().crash_dumps; !dumps.empty()) {
                    FILETIME created{}, ended{}, kernel{}, user{};
                    if (GetProcessTimes(process.hProcess, &created, &ended, &kernel, &user)) {
                        const unsigned long long when = (static_cast<unsigned long long>(created.dwHighDateTime) << 32u) | created.dwLowDateTime;
                        if (!::galaxy::crash::write_hand_over(dumps, process.dwProcessId, when)) {
                            log_line("host:", ("the new process could not be named in " + ::galaxy::path_text(dumps / "restarted")).c_str());
                        }
                    }
                }
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
            } else {
                // The player asked for a start again: told why there is none.
                const DWORD why = GetLastError();
                log_line("host:", ("the game could not start again: error " + std::to_string(why)).c_str());
#if defined(NEBULA_HOST_RENDERER)
                if (::galaxy::ordinary_start()) {
                    const std::string language = crash_dialog_language();
                    const std::wstring title = wide_of(galaxy::crash::translated("Nebula could not start again", language));
                    const std::wstring text = wide_of(galaxy::crash::translated("Start Nebula again yourself.", language));
                    MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_ICONWARNING | MB_OK | MB_SETFOREGROUND | MB_TOPMOST);
                }
#endif
            }
            if (startup.lpAttributeList != nullptr) DeleteProcThreadAttributeList(startup.lpAttributeList);
        }
    }
#elif defined(__ANDROID__) && defined(NEBULA_HOST_RENDERER)
    if (restart) {
        // The activity ends this process once the new one is on its way.
        galaxy::render::host_window::start_again(static_cast<galaxy::render::host_window::Restart>(gRestartKind));
        std::this_thread::sleep_for(std::chrono::seconds(5));
        log_line("host:", "the app did not start the game again: it ends instead");
    }
#elif !(defined(__APPLE__) && TARGET_OS_IPHONE)
    if (restart && gArgv != nullptr) {
        // This process becomes the game again (exec: the same process id, so a tool waiting for it follows it as it
        // is), the running executable with this start's arguments and the ones a restart adds (add_restart_argument).
        // Every C stream is written out first; every file this start opened (the pak, the log, the facts, the sound
        // dump) is closed by the exec itself, only standard input, output and error stay.
        std::fflush(nullptr);
#if defined(__APPLE__)
        std::uint32_t size = 0u;
        _NSGetExecutablePath(nullptr, &size);
        std::string exe(size, '\0');
        if (_NSGetExecutablePath(exe.data(), &size) != 0) exe.clear();
        const char* const folder = "/dev/fd";
#else
        std::string exe = "/proc/self/exe";
        // An AppImage: the image file itself, which mounts itself again (the program in the old mount goes with the
        // mount, which ends when the descriptors closed at the exec do). A folder install that an update moved to another
        // version: its nebula-launch, which starts that one (/proc/self/exe is still the version that was running).
        if (const char* image = std::getenv("APPIMAGE"); image != nullptr && image[0] == '/') {
            exe = image;
#if defined(NEBULA_UPDATE_CHECK)
        } else if (const fs::path launcher = galaxy::update::restart_launcher(galaxy::program_directory()); !launcher.empty()) {
            exe = launcher.string();
#endif
        }
        const char* const folder = "/proc/self/fd";
#endif
        std::vector<char*> arguments;
        for (char** argument = gArgv; *argument != nullptr; ++argument) arguments.push_back(*argument);
#if defined(NEBULA_HOST_START_AGAIN)
        for (std::string& added : gRestartExtra) arguments.push_back(added.data());
#endif
#if defined(NEBULA_HOST_RENDERER)
        static char imports_taken_key[] = "--imports-taken";
        static char imports_taken_value[] = "1";
        if (galaxy::render::native_settings_launch_imports_taken()) {
            arguments.push_back(imports_taken_key);
            arguments.push_back(imports_taken_value);
        }
#endif
        arguments.push_back(nullptr);
        std::error_code error;
        std::vector<int> open;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder, error)) {
            const std::string name = entry.path().filename().string();
            char* end = nullptr;
            const long fd = std::strtol(name.c_str(), &end, 10);
            if (end != name.c_str() && *end == '\0' && fd > 2) open.push_back(static_cast<int>(fd));
        }
        for (const int fd : open) {
            const int flags = fcntl(fd, F_GETFD);
            if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
        }
        if (!exe.empty()) execv(exe.c_str(), arguments.data());
        log_line("host:", ("the game could not start again: " + std::string(std::strerror(errno))).c_str());
        galaxy::whole_lines::flush();
    }
#else
    (void)restart;  // an iOS app cannot replace its own image: kHostStartsAgain is false there
#endif
#if defined(_WIN32)
#if defined(NEBULA_HOST_RENDERER)
    galaxy::host::stop_all_rumble();
#endif
    // Saves and logs are out. No library's detach runs: Streamline's faults on state from before a lost card.
    if (restart && gHandOver != nullptr) hand_over(gHandOver, gHandOverCooked);
    TerminateProcess(GetCurrentProcess(), 0);
#endif
    std::_Exit(0);
}

// How long a host thread that is not the game's waits for the game thread to stop the mods at the game's end (N-2020):
// one frame at the slowest the game runs, with room for each mod's stop writing its data.
constexpr std::chrono::milliseconds kQuitModsWait{2000};

void svc_app_exit(void*) {
    galaxy::mods::quit_mods(kQuitModsWait);  // the game thread: at once
#if defined(NEBULA_HOST_RENDERER)
#if defined(NEBULA_UPDATE_CHECK) && defined(_WIN32)
    // The notice's Update: Nebula Setup installs it once the game has left.
    if (galaxy::ui::launcher_poll() == galaxy::ui::LauncherModel::kChoiceUpdate && !galaxy::update::start_setup_update()) {
        log_line("host:", "Nebula Setup could not start to install the update");
    }
#endif
#endif
    finish_and_exit(false);
}

// The layers mods' code chooses (luma.h LumaModInfo.layers). The content is cooked with the record
// (galaxy::mods::code_layers_record); an answer that differs from it starts the game again once.
// gStartedAgainForLayers: this process was started again for layers (the record's restart file was there at the
// start), so it never starts again for them: no loop is possible. A background cook of this start waits for the
// answer (gLayersWait) and is planned with it, so a new mod gets one start-again, not two.
bool gStartedAgainForLayers = false;
std::mutex gLayersMutex;
std::condition_variable gLayersAnswered;
bool gLayersWait = false;      // a background cook waits for the answer
bool gLayersAnswer = false;    // the answer is in (or none will come)
std::optional<galaxy::mods::ModPlan> gLayersPlan;  // the plan made with a changed answer
// The start's scan, its game and language, kept to plan again with a changed answer.
std::vector<galaxy::mods::ModInfo> gStartMods;
std::string gStartGameId;
std::string gStartLanguage;
// Dev Mode's tables and messages reloads (dev_recook): the start's scan, game and language, kept to plan the mods again,
// and where they are cooked. Set only with Dev Mode on.
std::vector<galaxy::mods::ModInfo> gDevCookMods;
std::string gDevCookGameId;
std::string gDevCookLanguage;
fs::path gDevCookFolder;      // <settings>/mods/.cooked
std::uint32_t gDevCooks = 0;  // reload-<n>.pak: this session's cooks for reloads (one reload at a time)
bool dev_mode_on();
galaxy::mods::OverlayRecook dev_recook(bool shaders);

// Ends the background cook's wait: with a plan made from a changed answer, or with none (cook as planned).
void layers_answered(std::optional<galaxy::mods::ModPlan> plan) {
    {
        const std::lock_guard<std::mutex> lock(gLayersMutex);
        if (gLayersAnswer) return;
        gLayersAnswer = true;
        gLayersPlan = std::move(plan);
    }
    gLayersAnswered.notify_all();
}

// start_plugins' choose: every begun mod's answer, compared with the record. Only a mod's own code layers count; any
// other name is said once in the mod log. Equal: the start goes on.
void layers_chosen(const std::vector<galaxy::mods::ChosenLayers>& chosen) {
    const galaxy::mods::CodeLayers record = galaxy::mods::code_layers_record();
    galaxy::mods::CodeLayers next = record;
    std::vector<std::string> changed;
    for (const galaxy::mods::ChosenLayers& one : chosen) {
        const galaxy::mods::PluginFile& plugin = *one.plugin;
        std::vector<std::string> said;
        for (const std::string& name : one.names) {
            const bool known = std::find(plugin.code_layers.begin(), plugin.code_layers.end(), name) != plugin.code_layers.end();
            if (known || std::find(said.begin(), said.end(), name) != said.end()) continue;
            said.push_back(name);
            log_line("mods:", (plugin.mod_id + ": its code chose the layer \"" + name + "\", which is not one of its code layers; it is left out").c_str());
            galaxy::modlog::add_row(3u, 0u, plugin.mod_id, 170u, "luma.json", "Layers.Unknown", {{"layer", name}});
        }
        if (plugin.code_layers.empty()) continue;  // nothing to choose: no record, never a start-again
        // In the manifest's order, each once, so the same choice always reads the same.
        std::vector<std::string> keep;
        for (const std::string& name : plugin.code_layers) {
            if (std::find(one.names.begin(), one.names.end(), name) != one.names.end()) keep.push_back(name);
        }
        const auto was = record.find(plugin.mod_id);
        if (was != record.end() ? was->second != keep : !keep.empty()) changed.push_back(plugin.mod_id);
        next[plugin.mod_id] = std::move(keep);
    }
    if (changed.empty()) {
        layers_answered(std::nullopt);
        return;
    }
    if (gStartedAgainForLayers) {
        // Started again for these layers, and the answer changed again: the cooked layers stay for this session.
        for (const std::string& mod : changed) {
            log_line("mods:", (mod + ": its code chose other layers again after the game started again for them; the cooked ones stay").c_str());
            galaxy::modlog::add_row(3u, 0u, mod, 171u, "", "Layers.Unstable", {});
        }
        layers_answered(std::nullopt);
        return;
    }
    if (!galaxy::mods::write_code_layers_record(next)) {
        log_line("mods:", "the layers the mods' code chose could not be written: the cooked ones stay");
        layers_answered(std::nullopt);
        return;
    }
    bool waits = false;
    {
        const std::lock_guard<std::mutex> lock(gLayersMutex);
        waits = gLayersWait;
    }
    if (waits) {
        // This start cooks in the background: that cook takes the new layers, and its start-again follows.
        log_line("mods:", "the mods' code chose other layers: the files being prepared use them");
        layers_answered(galaxy::mods::plan_mod_changes(gPak.store, gStartGameId, gStartLanguage, gStartMods));
        return;
    }
    std::string ids;
    for (const std::string& mod : changed) ids += (ids.empty() ? "" : ", ") + mod;
    if constexpr (!kHostStartsAgain) {
        // This host cannot start the game again (finish_and_exit): the record is written, so the next start cooks with
        // the new layers; this one goes on with the cooked ones.
        log_line("mods:", ("the code of " + ids + " chose other layers than the content was cooked with: they are used from the next start").c_str());
        layers_answered(std::nullopt);
        return;
    }
    log_line("mods:", ("the code of " + ids + " chose other layers than the content was cooked with: the game starts again with them").c_str());
    std::ofstream(galaxy::mods::code_layers_restart_file(), std::ios::binary) << "layers\n";
    galaxy::mods::quit_mods(kQuitModsWait);
    finish_and_exit(true);
}

void svc_mods_start(void*) {
    // A background cook waiting for the layers' answer is let go however this ends (no code, a crash flag, no answer).
    struct AnswerAtEnd {
        ~AnswerAtEnd() { layers_answered(std::nullopt); }
    } answer_at_end;
    // The last run crashed with mods' code on and no mod could be named (mods.h take_safe_start): every mod's code
    // stays off for this run. A dev mod's code stays on: its maker is working on that crash (mods.h dev_mods).
    if (galaxy::mods::code_off_after_crash() && !gPlugins.empty()) {
        log_line("mods:", galaxy::mods::dev_mods().empty() ? "the last run crashed with mods' code on: it stays off for this run"
                                                            : "the last run crashed with mods' code on: it stays off for this run, but for the dev mods");
        std::erase_if(gPlugins, [](const galaxy::mods::PluginFile& p) {
            return !galaxy::mods::dev_mod(p.mod_id) && !galaxy::mods::harness_half(p.mod_id);
        });
    }
    // The plain module has no rows: no mod's code starts with it. The choice at start saw no such mod, or the crash flag
    // above turned its code off; one here means the mods changed between that look and this start,
    // and its code waits for the next start.
    if (galaxy::game_module::plain_loaded() && !gPlugins.empty()) {
        log_line("mods:", "a mod with code was turned on after the game module was chosen: its code starts at the next start");
        gPlugins.clear();
    }
    // The mod log (galaxy/mod_log.h): how many mods are on, and the harness's facts in a harness run. With none it is
    // never made.
    galaxy::modlog::begin(
        [](const char* name) -> void* {
#if defined(_WIN32)
            return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(gModule.module), name));
#else
            return dlsym(gModule.module, name);
#endif
        },
        gModsOn);
    // The game sounds mods replace (sound.md 6; the audio service), code or none. A module without the replacer is
    // left alone.
    galaxy::luma_audio::set_replacements([](const char* name) -> void* {
#if defined(_WIN32)
        return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(gModule.module), name));
#else
        return dlsym(gModule.module, name);
#endif
    });
    // What the start's check and the cook said, in the mod log: after the mods' code started, or here with no mod that
    // changes the game itself (texture pack pictures or patches alone).
    const auto log_the_start = [] {
        // The start check's one line when a part was missing (every mod off this session).
        if (gMissingPart) galaxy::startcheck::report(*gMissingPart);
        // Each mod whose code did not start, in the mod log as the Mods page says it.
        galaxy::modlog::add_not_started();
        // Each placed package through the validator, its findings in the mod log (kept: nothing runs when nothing
        // changed).
        galaxy::modlog::add_start_findings();
        // The cooker's facts for the store attached this run: its refusals and notes, and in a harness run what it
        // cooked.
        galaxy::modlog::add_cook_facts(gCookFacts, gCookOwners);
    };
    // Any mod at all tells the game: a stage then holds more than its level asks for.
    if (!gModsChangeGame) {
        log_the_start();
        return;
    }
    // A crash from here says the mods' code was on (the record was armed at the scan).
    galaxy::mod_crash::set_code_on(!gPlugins.empty());
    const auto game_api = reinterpret_cast<const NebulaModApi* (*)()>(find_symbol(gModule.module, "nebula_game_mod_api"));
#if defined(NEBULA_HOST_RENDERER)
    galaxy::mods::set_achievement_store(galaxy::achievements::unlock_mod);
#endif
#if defined(NEBULA_HOST_RENDERER)
    galaxy::mods::set_message_language(galaxy::game_language_folder(
        gPak.store.game_id(), story_language()));
#endif  // a headless host has no language setting: refusals stay in English, the default
    galaxy::mods::start_plugins(gPlugins, gModRows, game_api(),
                                [](const char* name) -> void* {
#if defined(_WIN32)
                                    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(gModule.module), name));
#else
                                    return dlsym(gModule.module, name);
#endif
                                },
                                [](const char* text) { log_line("mods:", text); }, layers_chosen);
    // After the last mod's start, before the title (luma_refs.h), on the game thread: each placement of a class only
    // code makes, from the start's check, looked up in the game's factory now that the mods' code has made its classes.
    // One nobody makes is named in the mod log and placed as the placeholder object. With no mod a player turned on
    // (the harness's own game half alone) it is not called.
    if (gPlayersModsOn != 0) {
#if defined(_WIN32)
        const auto check = reinterpret_cast<LumaRefsCheckAfterStart>(
            GetProcAddress(static_cast<HMODULE>(gModule.module), "luma_refs_check_after_start"));
#else
        const auto check = reinterpret_cast<LumaRefsCheckAfterStart>(dlsym(gModule.module, "luma_refs_check_after_start"));
#endif
        if (check != nullptr) {
            const std::vector<galaxy::modlog::AfterStartRow> rows = galaxy::modlog::after_start_rows();
            std::vector<LumaAfterStartRef> refs;
            refs.reserve(rows.size());
            for (const galaxy::modlog::AfterStartRow& row : rows) {
                refs.push_back({row.mod.c_str(), row.class_name.c_str(), row.file.c_str(), row.line});
            }
            check(refs.empty() ? nullptr : refs.data(), static_cast<uint32_t>(refs.size()));
        } else {
            log_line("mods:", "the game module has no luma_refs_check_after_start: placements of classes only code makes are not checked");
        }
    }
#if defined(NEBULA_HOST_RENDERER)
    tell_recomp_mod_achievements();
#endif
    log_the_start();
}

void svc_app_restart(void*) {
    galaxy::mods::quit_mods(kQuitModsWait);  // the game thread: at once
    finish_and_exit(true);
}


// The mod tools (run_mods_tool): an argument names one.
bool is_mods_tool(std::string_view word) {
    return galaxy::mod_support() && (word == "--import-mod" || word == "--list-mods" || word == "--remove-mod");
}

// Where the mods tool's option stands among the arguments, wherever it is (the folder options may come first, as a
// script writes them); 0 for a start of the game.
int mods_tool_at(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (is_mods_tool(argv[i])) return i;
    }
    return 0;
}

// The launch arguments a mods tool takes too: the folders it works in.
bool is_tool_folder_option(std::string_view key) {
    // --saves and --module: what a Mac or iPhone app's launch adds itself (apple_host.mm launch_arguments).
    return key == "--data" || key == "--settings" || key == "--crash-dumps" || key == "--shipped-mods" || key == "--saves" ||
           key == "--module";
}

}  // namespace


#if defined(NEBULA_HOST_RENDERER)
#include "galaxy/mod_import.h"

#if defined(__APPLE__)
// The importer, linked into the program on Apple (platform/apple/metal.cmake; crates/nebula-import/src/jni.rs).
extern "C" int nebula_cook_overlay(const char* plan, const char* output);
#endif

namespace {

std::string json_text(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (static_cast<unsigned char>(c) < 0x20u) {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += escaped;
        } else {
            out.push_back(c);
        }
    }
    return out + "\"";
}


// The game's language folders: the disc's, and the language packs' among the mods on at the start.
std::vector<std::string> gGameLanguages;

// The mods' disc files, cooked once into a store the game reads over its own (cook/overlay.rs): by the cooker beside
// this program, again when what they change has changed. A failure leaves the game as it is and says why in the log.
void cook_mod_files(const galaxy::mods::ModPlan& plan, const fs::path& settings_folder, const std::string& game_id);

// The shaders the mods' models need and no file brought (mod_shaders.h). They are built once the renderer has started,
// as the device it chose decides their forms, and looked at again at every start: what is missing is built then, so
// a build that failed, was stopped or left a damaged file mends itself.
struct ModShaders {
    bool wanted = false;  // the mods have files to cook, so the cooked folder's texts are theirs
    fs::path folder;      // <mods>/.cooked
    std::vector<fs::path> brought;
    std::string mod;  // the one mod the log's line can name; "" with more
};
ModShaders gModShaders;
std::mutex gModShadersMutex;
std::condition_variable gRendererChosen;
bool gRendererIsChosen = false;
bool gModCookRunning = false;  // the cook's own thread builds the shaders before it starts the game again
std::string cooker_identity();

galaxy::render::ModShaderOptions mod_shader_options() {
    galaxy::render::ModShaderOptions options;
    options.build = cooker_identity();
    return options;
}

// Builds what is missing and says what failed, in the run's log and in Mods > Log. A progress file while it runs.
galaxy::render::ModShaderBuild build_mod_shaders() {
    fs::path progress = gModShaders.folder / "mods.progress";
    const auto start = Clock::now();
    const galaxy::render::ModShaderBuild built = galaxy::render::build_missing_mod_shaders(
        gModShaders.folder / "mods.sources", gModShaders.brought, gModShaders.folder / "built.shaders",
        [progress](unsigned done, unsigned total) {
            std::ofstream out(progress);
            out << done << ' ' << total << '\n';
        },
        mod_shader_options());
    std::error_code error;
    fs::remove(progress, error);
    char text[96];
    if (built.wanted != 0u) {
        std::snprintf(text, sizeof(text), "%u of %u shaders built here (%u forms, %lld ms)", built.built, built.wanted, built.stages,
                      static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count()));
        log_line("mods:", text);
    }
    if (built.failed != 0u) {
        std::snprintf(text, sizeof(text), "%u shader programs are missing, %u of them tried again at the next start",
                      built.failed, built.again);
        log_line("mods:", text);
        log_line("mods:", built.problem.c_str());
        const std::string count = std::to_string(built.failed);
        const std::string why = built.problem;
        const std::string mod = gModShaders.mod;
        const bool again = built.again != 0u;
        galaxy::modlog::after_begin([count, why, mod, again] {
            galaxy::modlog::add_row(galaxy::modlog::kSourceCook, 0u, mod, again ? 176u : 175u, "",
                                    again ? "ModShaders.Later" : "ModShaders.Failed", {{"count", count}, {"why", why}});
        });
    }
    return built;
}

void load_built_mod_shaders() {
    std::error_code error;
    const fs::path built = gModShaders.folder / "built.shaders";
    if (fs::is_regular_file(built, error) &&
        galaxy::render::load_mod_shaders(built) != galaxy::render::ModShadersResult::Loaded) {
        log_line("mods:", "the shaders built here could not be read: they are built again at the next start");
        fs::remove(built, error);
    }
}
#if defined(NEBULA_HOST_RENDERER)
// Where a runtime cook's shaders are built (prepare_mod_files sets it, the assets cooking thread uses it).
fs::path gRuntimeShaderWork;
std::string build_runtime_shaders(const galaxy::luma_assets::ShaderFiles& files) {
    std::error_code error;
    fs::remove_all(gRuntimeShaderWork, error);
    fs::create_directories(gRuntimeShaderWork, error);
    std::string why = galaxy::render::mod_shader_compiler_missing(gRuntimeShaderWork);
    for (const auto& [name, bytes] : files) {
        if (why.empty() && name.find_first_of("/\\:") == std::string::npos && name != "..") {
            std::ofstream out(gRuntimeShaderWork / name, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!out) {
                why = "its file could not be written";
            }
        }
    }
    if (why.empty()) {
        const fs::path programs = gRuntimeShaderWork / "built.shaders";
        const galaxy::render::ModShaderBuild built = galaxy::render::build_missing_mod_shaders(gRuntimeShaderWork, {}, programs, {});
        why = built.problem;
        if (why.empty() && built.built != 0u && galaxy::render::load_mod_shaders(programs) != galaxy::render::ModShadersResult::Loaded) {
            why = "it could not be read back";
        }
        if (why.empty()) {
            galaxy::render::load_mod_program_flags(gRuntimeShaderWork / "flags.tsv");
        }
    }
    fs::remove_all(gRuntimeShaderWork, error);
    return why;
}
#endif

// Whether a mod that is on imports LumaCore's `xr` service: its library's table (luma_mod) is read, and no code of
// the library runs on Windows. Only a mod whose code the player allowed is looked at.
bool imports_xr(const galaxy::mods::ModInfo& mod) {
    if (!mod.enabled || !mod.code_allowed || !mod.luma) return false;
    const std::string entry = galaxy::luma::code_entry(galaxy::luma::plugin_target());
    if (entry.empty()) return false;
    const fs::path library = mod.path / fs::path(entry);
    std::error_code error;
    if (!fs::is_regular_file(library, error)) return false;
    log_line("host:", ("[xr] reading a mod's imports: " + mod.id).c_str());
#if defined(_WIN32)
    const HMODULE loaded = LoadLibraryExW(library.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (loaded == nullptr) return false;
    const auto* info = reinterpret_cast<const LumaModInfo*>(GetProcAddress(loaded, "luma_mod"));
#else
    void* const loaded = dlopen(library.c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (loaded == nullptr) return false;
    const auto* info = static_cast<const LumaModInfo*>(dlsym(loaded, "luma_mod"));
#endif
    bool found = false;
    if (info != nullptr && info->size >= offsetof(LumaModInfo, start) && info->imports != nullptr) {
        for (std::uint32_t i = 0; i < info->import_count && i < 65536u && !found; ++i) {
            const LumaImport& row = info->imports[i];
            found = row.kind == LUMA_IMPORT_SERVICE && row.name != nullptr && std::strcmp(row.name, "xr") == 0;
        }
    }
#if defined(_WIN32)
    FreeLibrary(loaded);
#else
    dlclose(loaded);
#endif
    return found;
}

// `mods`: the start's scan (scan_mods(game_id) with the played language set).
void prepare_mod_files(const fs::path& settings_folder, const std::string& game_id, std::vector<galaxy::mods::ModInfo> mods) {
    const std::string language =
        galaxy::game_language_folder(game_id, story_language());
    // Started again because a mod's code chose other layers: read once and gone, so this start never starts again for
    // them.
    {
        std::error_code restart_error;
        const fs::path restarted = galaxy::mods::code_layers_restart_file();
        gStartedAgainForLayers = !restarted.empty() && fs::exists(restarted, restart_error);
        if (gStartedAgainForLayers) fs::remove(restarted, restart_error);
    }
    // Step 1 of a start with mods (mod_start_check.h): with a mod on, the game's own parts the mods need. One
    // missing: every mod is off this session, with one mod-log line; nothing of the mods runs. No mod on: no check.
    if (std::any_of(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& mod) { return mod.enabled; })) {
        // The cook writes about what the mods bring: their files' bytes are the estimate.
        std::uint64_t bring = 0;
        for (const galaxy::mods::ModInfo& mod : mods) {
            if (!mod.enabled) continue;
            std::error_code walk_error;
            for (fs::recursive_directory_iterator it(mod.path, walk_error), end; !walk_error && it != end; it.increment(walk_error)) {
                std::error_code size_error;
                if (!it->is_regular_file(size_error)) continue;
                // Unreadable, it counts nothing: file_size() then gives the largest number there is.
                if (const std::uintmax_t size = it->file_size(size_error); !size_error) bring += size;
            }
        }
        if (const std::optional<galaxy::startcheck::MissingPart> part =
                galaxy::startcheck::missing_part(gPak.store, settings_folder / "mods" / ".cooked", bring)) {
            log_line("mods:", ("a part a start with mods needs is missing (" + part->why + "): every mod is off this time").c_str());
            gMissingPart = part;  // said in the mod log once it exists (start_mods)
            for (galaxy::mods::ModInfo& mod : mods) {
                if (!is_harness_half(mod.id)) mod.enabled = false;
            }
        }
    }
    gStartPackages.clear();
    for (const galaxy::mods::ModInfo& mod : mods) {
        // A copy set aside for another of its id (used_instead) does not run, and is not "another installed mod" of it.
        if (mod.package && mod.used_instead.empty()) gStartPackages.push_back({mod.id, mod.path, mod.enabled});
    }
    // The validator's errors refuse a package at each start as at import (one reading, validator.md 2); its findings go
    // to the mod log once the log exists (add_start_findings).
    galaxy::modlog::check_packages(gStartPackages, game_id, language);
    for (galaxy::mods::ModInfo& mod : mods) {
        if (mod.package && mod.problem.empty() && galaxy::modlog::package_refused(mod.id)) {
            mod.problem = galaxy::modlog::refused_sentence();
        }
    }
    gModsOn = static_cast<std::uint32_t>(
        std::count_if(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& mod) { return mod.enabled; }));
    gPlayersModsOn = static_cast<std::uint32_t>(std::count_if(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& mod) {
        return mod.enabled && !is_harness_half(mod.id);
    }));
    // The answers the plan's granted lists come from: a declined permission's L506 is then the player's choice
    // (consent.md 2.3).
    galaxy::modlog::keep_permission_answers(mods);
    // A mod whose code may choose layers: the scan is kept to plan again with a changed answer. No such mod, no copy.
    if (std::any_of(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& mod) {
            return mod.enabled && mod.luma &&
                   std::any_of(mod.luma->layers.begin(), mod.luma->layers.end(), [](const galaxy::luma::Layer& layer) { return layer.when.code; });
        })) {
        gStartMods = mods;
        gStartGameId = game_id;
        gStartLanguage = language;
    }
    if (dev_mode_on()) {
        gDevCookMods = mods;
        gDevCookGameId = game_id;
        gDevCookLanguage = language;
        gDevCookFolder = settings_folder / "mods" / ".cooked";
        // The last session's reload cooks: none is attached now.
        std::error_code clean_error;
        for (fs::directory_iterator it(gDevCookFolder, clean_error), end; !clean_error && it != end; it.increment(clean_error)) {
            if (it->path().filename().string().rfind("reload-", 0) == 0) {
                std::error_code remove_error;
                fs::remove(it->path(), remove_error);
            }
        }
        galaxy::mods::set_overlay_recook(&dev_recook);
    }
    const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(gPak.store, game_id, language, std::move(mods));
    gPlugins = plan.plugins;
    gModRows = plan.rows;
    gModsChangeGame = !plan.files.empty() || !plan.merges.empty() || !plan.materials.empty() || !plan.plugins.empty() || !plan.rows.empty();
    if (!plan.save_folder.empty() && !gSaveDataPath.empty()) {
        // A clone starts from the player's save the first time, the rest starts new; the player's stays as it is.
        const fs::path mine = gSaveRoot / gSaveDataPath.substr(1);
        const fs::path theirs = plan.save_folder / gSaveDataPath.substr(1);
        using galaxy::save_transfer::copy_folder_whole;
        std::error_code save_error;
        // Each copy is made whole beside its place first, so a start cut off or a full drive never leaves a part of a save as the pack's.
        // Copy Vanilla Save Here (a pack's own saves): the player's main save in place of the pack's, which is kept
        // beside until the next such copy.
        // Never a copy of a main save an import left half changed.
        const bool half = saves_half_imported();
        if (!half && galaxy::mods::main_save_copy_waits(plan.save_folder) && fs::exists(mine, save_error)) {
            const fs::path kept = theirs.parent_path() / (theirs.filename().native() + fs::path(".before-copy").native());
            const bool copied = copy_folder_whole(mine, theirs, kept);
            // The wish goes once it is done or refused; a start cut off before this does it again.
            (void)galaxy::mods::take_main_save_copy(plan.save_folder);
            log_line("mods:", copied ? "the main save was copied to the pack's saves"
                                     : "the main save could not be copied to the pack's saves (is the drive full?): the pack's own stay as they were");
        } else if (!fs::exists(theirs, save_error) && !(half && plan.save_clone)) {
            if (!plan.save_start.empty()) {
                const fs::path start = plan.save_start / gSaveDataPath.substr(1);
                fs::create_directories(plan.save_folder, save_error);
                for (fs::recursive_directory_iterator it(plan.save_start, save_error), end; !save_error && it != end; it.increment(save_error)) {
                    if (it->path() == start) {
                        it.disable_recursion_pending();  // the saves themselves, last and whole
                        continue;
                    }
                    const fs::path place = plan.save_folder / it->path().lexically_relative(plan.save_start);
                    std::error_code file_error;
                    if (it->is_directory(file_error)) fs::create_directories(place, file_error);
                    else fs::copy_file(it->path(), place, fs::copy_options::skip_existing, file_error);
                }
                if (fs::exists(start, save_error) && !copy_folder_whole(start, theirs, {})) {
                    log_line("mods:", "the pack's starting save could not be copied (is the drive full?): the pack starts with no save");
                }
            } else if (plan.save_clone) {
                if (fs::exists(mine, save_error) && !copy_folder_whole(mine, theirs, {})) {
                    log_line("mods:", "the main save could not be copied to the mod's saves (is the drive full?): the mod starts with no save");
                }
                galaxy::save_transfer::copy_left_console_save(gSaveRoot, plan.save_folder, std::string_view(gPak.id, 4));
            }
            fs::create_directories(theirs, save_error);
        }
        gModSaveRoot = plan.save_folder;
        log_line("mods:", "saves go to the mod's save folder");
    }
    for (const std::string& note : plan.notes) {
        log_line("mods:", note.c_str());
    }
    cook_mod_files(plan, settings_folder, game_id);
#if defined(NEBULA_HOST_RENDERER)
    // draw.post's compiles write their scratch files beside the cooked mods (a test run keeps to its own folder).
    galaxy::render::set_mod_post_work_folder(settings_folder / "mods" / ".cooked");
    galaxy::render::set_mod_post_checker(&galaxy::modlog::check::check_post_text);
    // assets 1.2: a model cooked while the game runs may need a program the game lacks.
    gRuntimeShaderWork = settings_folder / "mods" / ".cooked" / "runtime-shaders";
    galaxy::luma_assets::set_shader_builder(&build_runtime_shaders);
#endif
    // What the .luma mods' materials need: what they brought (here), then what the game builds for them
    // (mod_shaders_ready, once the renderer has chosen the device). The flags program_table keeps for its own programs
    // are the cook's for the mods', beside the texts.
    galaxy::render::load_mod_program_flags(settings_folder / "mods" / ".cooked" / "mods.sources" / "flags.tsv");
    for (const fs::path& folder : plan.luma_folders) {
        std::error_code shaders_error;
        const fs::path shaders = folder / "shaders" / galaxy::render::program_file_name();
        if (fs::is_regular_file(shaders, shaders_error)) {
            const galaxy::render::ModShadersResult loaded = galaxy::render::load_mod_shaders(shaders);
            // Such a file adds nothing to what the cook found present: the shaders its models need are built here
            // (build_missing_mod_shaders, "shaders built here").
            if (loaded == galaxy::render::ModShadersResult::OtherInterface) {
                log_line("mods:", "its shaders are for another build of Nebula: the ones it needs are built here");
            } else if (loaded == galaxy::render::ModShadersResult::Unreadable) {
                log_line("mods:", "its shaders could not be read: the ones it needs are built here");
            }
        }
    }
}

#if defined(NEBULA_HOST_RENDERER)
// Called once the renderer has chosen its device, before the game starts.
void mod_shaders_ready() {
    {
        const std::lock_guard<std::mutex> lock(gModShadersMutex);
        gRendererIsChosen = true;
    }
    gRendererChosen.notify_all();
    if (gModCookRunning || !gModShaders.wanted) {
        return;
    }
    std::error_code error;
    const fs::path restarted = gModShaders.folder / "shaders.restarted";
    const bool may_restart = !fs::remove(restarted, error);
    const unsigned missing = galaxy::render::missing_mod_shader_stages(
        gModShaders.folder / "mods.sources", gModShaders.brought, gModShaders.folder / "built.shaders", mod_shader_options());
    // As the cook: the game's own screen while they compile. Then the game starts again, so that no model was read before
    // its programs were there. Never twice running, and not at all when nothing new was built.
    if (missing != 0u && (!::galaxy::launch_args().started_hidden || (galaxy::extensions::flags() & NEBULA_EXT_MODS_SCREEN) != 0u)) {
        gModsProgressFile = gModShaders.folder / "mods.progress";
        gModsPreparing.store(2u, std::memory_order_release);
        log_line("mods:", "preparing their shaders");
        std::thread([may_restart, restarted]() {
            const galaxy::render::ModShaderBuild built = build_mod_shaders();
            if (may_restart && built.added) {
                std::ofstream(restarted, std::ios::binary) << "shaders\n";
                galaxy::mods::quit_mods(kQuitModsWait);
                finish_and_exit(true);
            }
            load_built_mod_shaders();
            gModsPreparing.store(0u, std::memory_order_release);
        }).detach();
        return;
    }
    // Nothing to compile (the call then only says again what failed before), or a hidden run, which measures the game
    // with its mods from the start.
    (void)build_mod_shaders();
    load_built_mod_shaders();
}
#endif

// The cooker failed as a whole: why is in `<store>.why` (cook/overlay.rs), as it has no console to say it in.
void cook_failed(const fs::path& overlay) {
    fs::path why_file = overlay;
    why_file.replace_extension("why");
    std::ifstream in(why_file, std::ios::binary);
    std::string why((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!why.empty() && (why.back() == '\n' || why.back() == '\r')) why.pop_back();
    log_line("mods:", why.empty() ? "the mods' files could not be cooked: the game runs without them"
                                  : ("the mods' files could not be cooked: the game runs without them: " + why).c_str());
    // Its refusals are why: they reach the mod log as an attached cook's do (the cooker writes the file either way).
    gCookFacts = overlay;
    gCookFacts.replace_extension("facts");
}

// The cooker this build runs, by its file's size and time: another cooker (a new build, with its own applier and
// cooks) cooks the mods again. "none" when it is not found; the cook then fails and says so.
std::string cooker_identity() {
#if defined(_WIN32)
    const fs::path cooker = fs::path(::galaxy::windows::executable_path()).parent_path() / "nebula-import.exe";
#else
    fs::path cooker;
    if (void* const library = dlopen("libnebula_import.so", RTLD_NOW | RTLD_LOCAL)) {
        Dl_info info{};
        if (void* const cook = dlsym(library, "nebula_cook_overlay"); cook != nullptr && dladdr(cook, &info) != 0 && info.dli_fname != nullptr) {
            cooker = fs::path(info.dli_fname);
        }
    }
#endif
    std::error_code error;
    const auto size = fs::file_size(cooker, error);
    if (error) return "cooker none\n";
    const auto time = fs::last_write_time(cooker, error).time_since_epoch().count();
    return "cooker " + std::to_string(size) + " " + std::to_string(static_cast<long long>(time)) + "\n";
}

// The cooker (nebula-import overlay) on `plan_file`, writing the mods' store `overlay`: false when it failed, with why in
// `<overlay>.why` (cook/overlay.rs).
bool run_cooker(const fs::path& plan_file, const fs::path& overlay) {
#if defined(_WIN32)
    const fs::path cooker = fs::path(::galaxy::windows::executable_path()).parent_path() / "nebula-import.exe";
    std::wstring command = L"\"" + cooker.wstring() + L"\" overlay \"" + plan_file.wstring() + L"\" --output \"" +
                           overlay.wstring() + L"\"";
    PROCESS_INFORMATION process{};
    DWORD exit_code = 1;
    // It ends with the game however the game ends (windows_child.h); a start-again comes only after it ended.
    ::galaxy::windows::child_note().store([](const char* text) { log_line("mods:", text); });
    if (::galaxy::windows::start_child(cooker.c_str(), command, CREATE_NO_WINDOW, process) != ::galaxy::windows::ChildStart::NotStarted) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &exit_code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    } else {
        log_line("mods:", "the cooker (nebula-import) could not start");
    }
    if (exit_code != 0u) {
        return false;
    }
#elif defined(__APPLE__)
    // The importer is linked into the program (platform/apple/metal.cmake).
    if (nebula_cook_overlay(utf8_of(plan_file).c_str(), utf8_of(overlay).c_str()) != 0) {
        return false;
    }
#else
    // The importer's library.
    using CookOverlay = int (*)(const char*, const char*);
    void* const library = dlopen("libnebula_import.so", RTLD_NOW | RTLD_LOCAL);
    const auto cook = library != nullptr ? reinterpret_cast<CookOverlay>(dlsym(library, "nebula_cook_overlay")) : nullptr;
    if (cook == nullptr || cook(utf8_of(plan_file).c_str(), utf8_of(overlay).c_str()) != 0) {
        return false;
    }
#endif
    return true;
}

// Each file or archive of `fresh` under its folder `folder` (at `prefix`) whose bytes are not those the game's store finds
// at its path now: counted into `out`, with whether one is a stage's or a language's messages.
void count_recooked(const galaxy::assets::AssetStore& fresh, std::int32_t folder, const std::string& prefix,
                    galaxy::mods::OverlayRecook& out, unsigned depth) {
    for (std::uint32_t i = 0;; ++i) {
        const std::optional<galaxy::assets::Entry> item = fresh.child(folder, i);
        if (!item || item->name == nullptr) break;
        const std::string path = prefix.empty() ? std::string(item->name) : prefix + "/" + item->name;
        if (item->folder && !item->archive) {
            if (depth < 16u) count_recooked(fresh, item->index, path, out, depth + 1u);
            continue;
        }
        const std::optional<galaxy::assets::Entry> now = gPak.store.find(path);
        const auto length = static_cast<std::size_t>(item->length);
        bool same = now && now->length == item->length;
        if (same && length != 0u) {
            const std::uint8_t* const fresh_bytes = fresh.map(item->position, length);
            const std::uint8_t* const now_bytes = gPak.store.map(now->position, length);
            same = fresh_bytes != nullptr && now_bytes != nullptr && std::memcmp(fresh_bytes, now_bytes, length) == 0;
        }
        if (same) continue;
        ++out.changed;
        std::string lower = path;
        for (char& c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        out.stage = out.stage || lower.rfind("stagedata/", 0) == 0;
        out.messages = out.messages || lower.find("/messagedata/") != std::string::npos;
    }
}

// Dev Mode's tables and messages reloads (CONTRACT-M1-M2 8.3), on the reload's own thread: the session's mods planned
// again on the game's own files (game.pak opened again alone, as the start planned on it) and cooked to a store of their
// own, which then stands for the attached one (AssetStore::replace_overlay). What changed is what a find now gives
// differently.
galaxy::mods::OverlayRecook dev_recook(bool shaders) {
    galaxy::mods::OverlayRecook out;
    if (!gPak.store.has_overlay()) {
        out.ok = true;
        out.restart = true;
        out.why = "restart to apply: the game started with no mods' files";
        return out;
    }
    galaxy::assets::AssetStore game;
    if (!game.open(gPak.store_file)) {
        out.why = "game.pak could not be read again";
        return out;
    }
    const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(game, gDevCookGameId, gDevCookLanguage, gDevCookMods, false);
    const std::string name = "reload-" + std::to_string(++gDevCooks);
    const fs::path plan_file = gDevCookFolder / (name + ".plan");
    const fs::path overlay = gDevCookFolder / (name + ".pak");
    if (!galaxy::io::write_file_atomically(plan_file, galaxy::mods::plan_text(plan, gDevCookGameId))) {
        out.why = "the plan could not be written";
        return out;
    }
    if (!run_cooker(plan_file, overlay)) {
        fs::path why_file = overlay;
        why_file.replace_extension("why");
        std::ifstream in(why_file, std::ios::binary);
        std::string why((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        while (!why.empty() && (why.back() == '\n' || why.back() == '\r')) why.pop_back();
        out.why = why.empty() ? "the mods could not be cooked" : "the mods could not be cooked: " + why;
        return out;
    }
    {
        galaxy::assets::AssetStore fresh;
        if (!fresh.open(overlay)) {
            out.why = "the cooked mods could not be read";
            return out;
        }
        count_recooked(fresh, 0, std::string(), out, 0u);
    }
    if (shaders) {
        // The programs whose text changed (a program is its text's hash: the others are loaded already and skipped),
        // built and loaded before the cooked files are put in place, so a compile error leaves the last cook and its
        // programs as they were (CONTRACT 8.3). A model takes the new ones when it is read again.
        fs::path sources = overlay;
        sources.replace_extension("sources");
        std::vector<fs::path> brought;
        for (const fs::path& mod : plan.luma_folders) {
            brought.push_back(mod / "shaders" / galaxy::render::program_file_name());
        }
        const fs::path programs = gDevCookFolder / (name + ".shaders");
        const galaxy::render::ModShaderBuild built = galaxy::render::build_missing_mod_shaders(sources, brought, programs, {});
        if (!built.problem.empty()) {
            out = {};
            out.why = built.problem;
            return out;
        }
        std::error_code programs_error;
        if (fs::is_regular_file(programs, programs_error) &&
            galaxy::render::load_mod_shaders(programs) != galaxy::render::ModShadersResult::Loaded) {
            out = {};
            out.why = "the mods' new shaders could not be read";
            return out;
        }
        galaxy::render::load_mod_program_flags(sources / "flags.tsv");
        out.programs = built.built;
    }
    // The game stopped waiting and said the reload failed: what runs stays (M-8).
    if (!galaxy::mods::overlay_recook_turn()) {
        out = {};
        out.why = "the game no longer waits for this reload";
        return out;
    }
    if (!gPak.store.replace_overlay(overlay)) {
        out = {};
        out.why = "the cooked mods could not be put in place";
        return out;
    }
    out.ok = true;
    log_line("mods:", ("Dev Mode: the mods cooked again (" + name + "): " + std::to_string(out.changed) + " files changed").c_str());
    return out;
}

void cook_mod_files(const galaxy::mods::ModPlan& plan, const fs::path& settings_folder, const std::string& game_id) {
    // A mod of texture pack pictures alone is cooked too: the cooker reads each picture as the pack reader does.
    if (plan.files.empty() && plan.merges.empty() && plan.patches.empty() && plan.textures.empty()) {
        return;
    }
    // Each plan line that can make a cook fact, by the paths that fact names (its store path, or the mod's file as the
    // plan writes it), with its mod: a merge by its own file, as two mods' merges add to one game file.
    gCookOwners.clear();
    for (const galaxy::mods::ModPlan::File& file : plan.files) {
        if (!file.mod_id.empty()) gCookOwners.emplace_back(file.disc, file.mod_id);
    }
    for (const galaxy::mods::ModPlan::File& merge : plan.merges) {
        if (!merge.mod_id.empty()) gCookOwners.emplace_back(galaxy::path_text(merge.host), merge.mod_id);
    }
    for (const galaxy::mods::ModPlan::Patch& patch : plan.patches) {
        if (!patch.mod_id.empty()) gCookOwners.emplace_back(galaxy::path_text(patch.host), patch.mod_id);
    }
    for (const galaxy::mods::ModPlan::Patch& texture : plan.textures) {
        if (!texture.mod_id.empty()) gCookOwners.emplace_back(galaxy::path_text(texture.host), texture.mod_id);
    }
    const fs::path folder = settings_folder / "mods" / ".cooked";
    gModShaders.wanted = true;
    gModShaders.folder = folder;
    gModShaders.brought.clear();
    for (const fs::path& mod : plan.luma_folders) {
        gModShaders.brought.push_back(mod / "shaders" / galaxy::render::program_file_name());
    }
    gModShaders.mod = plan.luma_folders.size() == 1u ? galaxy::path_text(plan.luma_folders.front().filename()) : std::string();
    const fs::path overlay = folder / "mods.pak";
    const fs::path signature_file = folder / "mods.signature";
    // Another build's shader interface or shader compiler means their shaders are built again; another cooker, that
    // the mods are cooked again (table-keys.md 9: cached by the mod list, the game and the applier).
    const auto signature_of = [game_id](const galaxy::mods::ModPlan& planned) {
        return galaxy::mods::plan_signature(planned, game_id) + galaxy::render::program_interface() + " " +
               std::to_string(galaxy::render::mod_shader_compiler_revision()) + "\n" + cooker_identity();
    };
    const std::string signature = signature_of(plan);
    std::error_code error;
    fs::create_directories(folder, error);
    std::string kept;
    {
        std::ifstream in(signature_file, std::ios::binary);
        kept.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (kept != signature || !fs::is_regular_file(overlay, error)) {
        const auto cook_now = [folder, overlay, signature_file, game_id](const galaxy::mods::ModPlan& plan, const std::string& signature) -> bool {
        const fs::path plan_file = folder / "mods.plan";
        if (!galaxy::io::write_file_atomically(plan_file, galaxy::mods::plan_text(plan, game_id))) {
            log_line("mods:", "the plan could not be written");
            return false;
        }
        std::error_code cook_error;
        fs::remove(signature_file, cook_error);
        if (!run_cooker(plan_file, overlay)) {
            cook_failed(overlay);
            return false;
        }
        // What a mod holds that couldn't be used: the rest of it goes ahead.
        {
            fs::path left_out = overlay;
            left_out.replace_extension("left_out");
            std::ifstream lines(left_out);
            std::string line;
            while (std::getline(lines, line)) {
                log_line("mods: left out:", line.c_str());
            }
        }
        // What the patches by key did that a player must hear of (table-keys: conflicts, rows not there, selectors'
        // counts, patches left out), one fact a line, for the log here and the Mods screen.
        {
            fs::path facts = overlay;
            facts.replace_extension("facts");
            std::ifstream lines(facts);
            std::string line;
            while (std::getline(lines, line)) {
                log_line("mods: patch:", line.c_str());
            }
        }
        if (!galaxy::io::write_file_atomically(signature_file, signature)) {
            log_line("mods:", "the signature could not be written");
        }
            return true;
        };
#if defined(NEBULA_HOST_RENDERER)
        // The game's own screen while they cook; then it starts again with them, so that they are there from its first file.
        // A hidden test run cooks first, as its measurements start from the game with its mods. So does a start that is
        // itself the start-again for a mod's code layers: a second start-again for the same layers is never made.
        if ((!::galaxy::launch_args().started_hidden || (galaxy::extensions::flags() & NEBULA_EXT_MODS_SCREEN) != 0u) &&
            !gStartedAgainForLayers) {
            gModsProgressFile = overlay;
            gModsProgressFile.replace_extension("progress");
            gModsPreparing.store(2u, std::memory_order_release);
            log_line("mods:", "preparing their files");
            // A mod whose code chooses layers: this cook waits for that answer (svc_mods_start, the game thread) and
            // is planned with it when it changed, so the start-again that follows has the chosen layers.
            const bool waits = std::any_of(plan.plugins.begin(), plan.plugins.end(),
                                           [](const galaxy::mods::PluginFile& plugin) { return !plugin.code_layers.empty(); });
            if (waits) {
                const std::lock_guard<std::mutex> lock(gLayersMutex);
                gLayersWait = true;
            }
            gModCookRunning = true;
            std::thread([cook_now, signature_of, plan, signature, waits]() {
                galaxy::mods::ModPlan used = plan;
                std::string used_signature = signature;
                bool chosen = false;
                if (waits) {
                    std::unique_lock<std::mutex> lock(gLayersMutex);
                    if (!gLayersAnswered.wait_for(lock, std::chrono::minutes(2), [] { return gLayersAnswer; })) {
                        log_line("mods:", "the mods' code gave no layers in time: the files are prepared with the layers they had");
                    } else if (gLayersPlan) {
                        used = std::move(*gLayersPlan);
                        gLayersPlan.reset();
                        chosen = true;
                    }
                }
                if (chosen) used_signature = signature_of(used);
                if (cook_now(used, used_signature)) {
                    // The texts are the cook's now: their shaders are built before the game starts again.
                    {
                        std::unique_lock<std::mutex> lock(gModShadersMutex);
                        gRendererChosen.wait(lock, [] { return gRendererIsChosen; });
                    }
                    gModShaders.brought.clear();
                    for (const fs::path& mod : used.luma_folders) {
                        gModShaders.brought.push_back(mod / "shaders" / galaxy::render::program_file_name());
                    }
                    (void)build_mod_shaders();
                    // Planned with this start's answer: the next start does not start again for layers.
                    if (chosen) std::ofstream(galaxy::mods::code_layers_restart_file(), std::ios::binary) << "layers\n";
                    galaxy::mods::quit_mods(kQuitModsWait);
                    finish_and_exit(true);
                }
                gModsPreparing.store(0u, std::memory_order_release);
            }).detach();
            return;
        }
#endif
        if (!cook_now(plan, signature)) {
            return;
        }
    }
    if (gPak.store.attach_overlay(overlay)) {
        gCookFacts = overlay;
        gCookFacts.replace_extension("facts");
        char text[96];
        std::snprintf(text, sizeof(text), "%zu files, %zu table or file merges and %zu patches by key applied", plan.files.size(),
                      plan.merges.size(), plan.patches.size());
        log_line("mods:", text);
    } else {
        log_line("mods:", "the mods' files could not be read: the game runs without them");
    }
}

// The game id from Setup's game.pak, read without mapping it; false (and nothing changed) for a file that is not one:
// the tools then work without it.
bool read_game_id(const fs::path& path, std::string& id) {
    std::string found = galaxy::assets::store_game_id(path);
    if (found.empty()) return false;
    id = std::move(found);
    return true;
}

// The folder of the mods that come with the game (LumaKit): --shipped-mods, else luma/mods beside the program.
fs::path shipped_mods_folder() {
    fs::path shipped = ::galaxy::launch_args().shipped_mods;
    if (shipped.empty() && !galaxy::package_directory().empty()) shipped = galaxy::package_directory() / "luma" / "mods";
    return shipped;
}

// The mod tools: Nebula --import-mod <folder or archive>..., --remove-mod <id> or --list-mods
// [--game <id>] [--pak <game.pak>] [--data, --settings or --crash-dumps <folder>], on the mods folder beside the
// settings (as the game uses it; the folder options read_launch_args took). One JSON line on stdout; exit code 0 when
// everything succeeded.
int run_mods_tool([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    std::vector<fs::path> args;
#if defined(_WIN32)
    int count = 0;
    if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i) args.emplace_back(wide[i]);
        LocalFree(wide);
    }
#else
    // Elsewhere the arguments are UTF-8 already (on a Mac, as the app's launch completed them).
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
#endif
    std::string game_id = "RMGE01";
    std::vector<fs::path> sources;
    fs::path pak;
    std::size_t tool = 0;
    while (tool < args.size() && !is_mods_tool(utf8_of(args[tool]))) ++tool;
    const bool list = tool < args.size() && args[tool] == "--list-mods";
    const bool remove = tool < args.size() && args[tool] == "--remove-mod";
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i == tool) continue;
        const std::string word = utf8_of(args[i]);
        if (args[i] == "--game" && i + 1u < args.size()) {
            game_id = utf8_of(args[++i]);
        } else if (args[i] == "--pak" && i + 1u < args.size()) {
            std::string id;
            pak = args[++i];
            if (read_game_id(pak, id)) {
                game_id = id;
            }
        } else if (is_tool_folder_option(word) && i + 1u < args.size()) {
            ++i;  // read_launch_args took it: not a mod to import
        } else if (word.rfind("--", 0) == 0) {
            // An option the tools do not take: said, nothing done (a word for the game is no mod to import).
            std::printf("{\"ok\":false,\"message\":%s}\n", json_text("unknown option " + word).c_str());
            return 2;
        } else {
            sources.push_back(args[i]);
        }
    }
    if (!list && sources.empty()) {
        std::printf("{\"ok\":false,\"message\":%s}\n",
                    json_text(remove ? "--remove-mod needs a mod id" : "--import-mod needs a file or folder").c_str());
        return 2;
    }
    const fs::path settings_folder = galaxy::runtime_settings_folder();
    if (settings_folder.empty()) {
        std::printf("{\"ok\":false,\"message\":\"no settings folder\"}\n");
        return 2;
    }
    std::error_code error;
    fs::create_directories(settings_folder / "mods", error);
    galaxy::mods::set_mods_folder(settings_folder / "mods", settings_folder / "mods.ini", game_id);
    // The import's check reads the game's own files, as the game's does (a store that does not open: unchecked).
    galaxy::assets::AssetStore store;
    struct Unset {
        ~Unset() { galaxy::modlog::set_check_store(nullptr); }
    } unset;
    if (!pak.empty() && store.open(pak)) galaxy::modlog::set_check_store(&store);
    if (remove) {
        std::string message;
        const bool ok = !sources.empty() &&
                        galaxy::mods::remove_mod(settings_folder / "mods", utf8_of(sources.front()), &message);
        std::printf("{\"ok\":%s,\"message\":%s}\n", ok ? "true" : "false", json_text(message).c_str());
        return ok ? 0 : 1;
    }
    if (list) {
        // A library that comes with the game (LumaKit) is part of it: left out, as the game's Mods page leaves it out.
        galaxy::mods::note_shipped_mods(shipped_mods_folder(), settings_folder / "mods");
        std::string out = "{\"ok\":true,\"folder\":" + json_text(utf8_of(settings_folder / "mods")) + ",\"mods\":[";
        bool first = true;
        for (const galaxy::mods::ModInfo& mod : galaxy::mods::scan_mods(game_id)) {
            if (galaxy::mods::built_in(mod)) continue;
            out += first ? "{" : ",{";
            first = false;
            out += "\"id\":" + json_text(mod.id) + ",\"enabled\":" + (mod.enabled ? "true" : "false") +
                   ",\"order\":" + std::to_string(mod.order) + ",\"riivolution\":" + (mod.riivolution ? "true" : "false") +
                   ",\"files\":" + ((mod.files || mod.loose) ? "true" : "false") + ",\"textures\":" +
                   (mod.textures ? "true" : "false") + ",\"movies\":" + (mod.movies ? "true" : "false") +
                   ",\"code_patches\":" + std::to_string(mod.code_patches) + ",\"problem\":" + json_text(mod.problem) +
                   ",\"languages\":[";
            for (std::size_t l = 0; l < mod.languages.size(); ++l) out += (l ? "," : "") + json_text(mod.languages[l]);
            out += "],\"options\":[";
            for (std::size_t o = 0; o < mod.options.size(); ++o) {
                const galaxy::mods::ModOption& option = mod.options[o];
                out += std::string(o ? "," : "") + "{\"key\":" + json_text(option.key) + ",\"section\":" +
                       json_text(option.section) + ",\"name\":" + json_text(option.name) +
                       ",\"selected\":" + std::to_string(option.selected) + ",\"choices\":[";
                for (std::size_t c = 0; c < option.choices.size(); ++c) {
                    const bool other = c < option.other_region.size() && option.other_region[c];
                    out += std::string(c ? "," : "") + "{\"name\":" + json_text(option.choices[c]) +
                           ",\"other_region\":" + (other ? "true" : "false") + "}";
                }
                out += "]}";
            }
            out += "],\"overlaps\":[";
            for (std::size_t o = 0; o < mod.overlaps.size(); ++o) {
                const galaxy::mods::ModOverlap& overlap = mod.overlaps[o];
                out += std::string(o ? "," : "") + "{\"other\":" + json_text(overlap.other) + ",\"above\":" +
                       (overlap.other_above ? "true" : "false") + ",\"files\":" + std::to_string(overlap.files) +
                       ",\"textures\":" + std::to_string(overlap.textures) +
                       ",\"settings\":" + std::to_string(overlap.settings) + "}";
            }
            out += "]}";
        }
        out += "]}";
        std::printf("%s\n", out.c_str());
        return 0;
    }
    // The mods that come with the game, installed or brought up to date first, as a start does: on a settings folder the
    // game has not started with yet, a mod that needs LumaKit is otherwise refused (L800, not installed). Said on stderr;
    // stdout keeps its one JSON line.
    for (const galaxy::mods::ShippedMod& mod : galaxy::mods::install_shipped_mods(shipped_mods_folder(), settings_folder / "mods")) {
        const std::string said = mod.ok ? mod.id + " " + mod.version + " installed from " + mod.file
                                        : mod.file + " was not installed: " + mod.message;
        std::fprintf(stderr, "mods: %s\n", said.c_str());
    }
    int failed = 0;
    std::string out = "{\"folder\":" + json_text(utf8_of(settings_folder / "mods")) + ",\"results\":[";
    // The same check as the game's own imports (validator.md 2 "at import"): against the packages placed now.
    const galaxy::mods::ImportCheck check = [](const fs::path& staged, const std::string& id, galaxy::mods::ImportResult& result) {
        std::vector<galaxy::modlog::StartPackage> others;
        for (const galaxy::mods::ModInfo& mod : galaxy::mods::scan_mods()) {
            if (mod.package && mod.id != id) others.push_back({mod.id, mod.path, mod.enabled});
        }
        const galaxy::modlog::ImportCheck found = galaxy::modlog::check_import(staged, others);
        result.checked = found.ran;
        result.refused = found.refused;
        for (const galaxy::modlog::ImportFinding& f : found.findings) {
            result.findings.push_back({f.error, f.code, f.file, f.text, f.line, f.column});
        }
        return !found.refused;
    };
    galaxy::mods::g_switch_converter = &galaxy::mods::switch_converter;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const galaxy::mods::ImportResult result =
            galaxy::mods::is_pack_file(sources[i])
                ? galaxy::mods::import_pack(sources[i], settings_folder / "mods", galaxy::modlog::check_pack_import())
                : galaxy::mods::import_mod(sources[i], settings_folder / "mods", {}, nullptr, check);
        failed += result.ok ? 0 : 1;
        std::string findings;
        for (const galaxy::mods::ImportResult::Finding& f : result.findings) {
            findings += std::string(findings.empty() ? "" : ",") + "{\"code\":" + std::to_string(f.code) + ",\"error\":" +
                        (f.error ? "true" : "false") + ",\"file\":" + json_text(f.file) + ",\"text\":" + json_text(f.text) + "}";
        }
        out += std::string(i ? "," : "") + "{\"ok\":" + (result.ok ? "true" : "false") + ",\"id\":" + json_text(result.id) +
               ",\"replaced\":" + (result.replaced ? "true" : "false") +
               ",\"already\":" + (result.already ? "true" : "false") + ",\"title\":" + json_text(result.title) + ",\"files\":" + std::to_string(result.files) +
               ",\"bytes\":" + std::to_string(result.bytes) + ",\"kinds\":" + json_text(result.kinds) +
               (result.switch_pictures != 0u
                    ? ",\"switch\":{\"pictures\":" + std::to_string(result.switch_pictures) + ",\"matched\":" +
                          std::to_string(result.switch_matched) + ",\"movies\":" + std::to_string(result.switch_movies) +
                          ",\"movies_in\":" + std::to_string(result.switch_movies_in) + "}"
                    : "") +
               ",\"message\":" + json_text(result.message) + ",\"checked\":" + (result.checked ? "true" : "false") +
               ",\"refused\":" + (result.refused ? "true" : "false") + ",\"findings\":[" + findings + "]}";
    }
    out += "],\"ok\":" + std::string(failed == 0 && !sources.empty() ? "true" : "false") + "}";
    std::printf("%s\n", out.c_str());
    return failed == 0 && !sources.empty() ? 0 : 1;
}

}  // namespace
#endif

namespace {

// Official Dev Mode (dev_session.h): what the start made of --dev-mode, for the log once it is open, and the saves it
// plays on. Desktop only; a phone or tablet takes none of it.
struct DevStart {
    bool asked = false;  // --dev-mode 1, or another Dev Mode option without it
    bool on = false;
    std::string why;     // why Dev Mode is off, when asked
    galaxy::dev_session::Saves saves = galaxy::dev_session::Saves::Isolated;
    std::vector<fs::path> mandatory;
    galaxy::dev_session::Session session;  // as taken, for a start-again (hand_on_dev_session)
};
DevStart gDevStart;

void take_dev_session() {
    const galaxy::LaunchArgs& args = galaxy::launch_args();
    gDevStart.asked = args.dev_mode || !args.dev_session.empty() || !args.mandatory_mods.empty() || !args.dev_save.empty();
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
    if (gDevStart.asked) gDevStart.why = "this device has no Dev Mode";
    return;
#else
    if (!gDevStart.asked) return;
    if (!args.dev_mode) {
        gDevStart.why = "--dev-session, --mandatory-mod and --dev-save are taken only with --dev-mode 1";
        return;
    }
    if (args.dev_session.empty()) {
        gDevStart.why = "--dev-mode 1 needs --dev-session, the session file LumaLink writes";
        return;
    }
    std::optional<galaxy::dev_session::Saves> saves;
    if (!args.dev_save.empty()) {
        saves = galaxy::dev_session::saves_named(args.dev_save);
        if (!saves) {
            gDevStart.why = "--dev-save is not isolated, main or preset:120stars";
            return;
        }
    }
    galaxy::dev_session::Verdict verdict = galaxy::dev_session::take(args.dev_session);
    if (!verdict.ok) {
        gDevStart.why = "the session file was not taken: " + verdict.why;
        return;
    }
    gDevStart.on = true;
    gDevStart.session = verdict.session;
    gDevStart.saves = saves.value_or(verdict.session.saves);
    gDevStart.mandatory = args.mandatory_mods;
    for (const fs::path& file : verdict.session.mandatory) {
        if (std::find(gDevStart.mandatory.begin(), gDevStart.mandatory.end(), file) == gDevStart.mandatory.end()) gDevStart.mandatory.push_back(file);
    }
    std::vector<std::string> ids = args.mod_dev;
    for (const std::string& id : verdict.session.dev_mods) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    galaxy::g_launch_args.mod_dev = std::move(ids);
#endif
}

void hand_on_dev_session() {
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
    // A start-again (after a cook, a language or a renderer change) stays in Dev Mode (MODQA-041): LumaLink's file was
    // removed when taken, so the session goes on in a file of its own for the new start's parent: this process on
    // Windows, which starts the new one; on Linux and macOS the new image is this process, its parent LumaLink.
    if (!gDevStart.on) return;
#if defined(_WIN32)
    const std::uint64_t parent = GetCurrentProcessId();
#else
    const std::uint64_t parent = galaxy::dev_session::this_start().parent_pid;
#endif
    const fs::path file = galaxy::dev_session::hand_on(gDevStart.session, parent);
    if (file.empty()) {
        log_line("dev mode:", "the session could not be handed on: the next start is not in Dev Mode");
        return;
    }
    add_restart_argument("--dev-session");
    add_restart_argument(file);
#endif
}

#if defined(_WIN32)
std::optional<fs::path> dev_session_for_sibling() {
    if (!gDevStart.on) return fs::path();
    fs::path file = galaxy::dev_session::hand_on(gDevStart.session, GetCurrentProcessId());
    if (file.empty()) return std::nullopt;
    return file;
}
#endif

// The save folder a start plays on: the player's, or Dev Mode's own under it.
fs::path dev_save_root(const fs::path& saves) {
    if (!gDevStart.on || saves.empty()) return saves;
    const std::string_view folder = galaxy::dev_session::saves_folder(gDevStart.saves);
    return folder.empty() ? saves : saves / folder;
}

// The command line's launch arguments (launch_args.h, docs/using-nebula/command-line-arguments.md), before anything reads them. Paths come
// from the UTF-16 command line on Windows: argv is in the system's code page, which cannot hold every folder name.
void read_launch_args(int argc, char** argv) {
    galaxy::LaunchArgs& args = galaxy::g_launch_args;
    bool imports_taken = false;  // --imports-taken 1
#if defined(_WIN32)
    int wide_count = 0;
    LPWSTR* const wide = CommandLineToArgvW(GetCommandLineW(), &wide_count);
#endif
    const auto path_at = [&](int index) {
#if defined(_WIN32)
        if (wide != nullptr && index < wide_count) {
            return fs::path(wide[index]);
        }
#endif
        return fs::path(argv[index]);
    };
    // A mods tool (--import-mod a.luma b.luma --pak P --data D) has its own words between the options, so only its
    // folder options are read, wherever they are (LumaLink's `run` names the data folder it found); a start's
    // arguments are pairs.
    if (mods_tool_at(argc, argv) > 0) {
        for (int i = 1; i + 1 < argc; ++i) {
            const std::string_view key = argv[i];
            if (key == "--data") {
                args.data = path_at(++i);
            } else if (key == "--settings") {
                args.settings = path_at(++i);
            } else if (key == "--crash-dumps") {
                args.crash_dumps = path_at(++i);
            } else if (key == "--shipped-mods") {
                args.shipped_mods = path_at(++i);
            }
        }
    }
    // The folders wherever they stand: a start that ends on an option it does not know still reports into them.
    if (mods_tool_at(argc, argv) == 0) {
        if (const int at = galaxy::option_value_at(argc, argv, "--data"); at > 0) args.data = path_at(at);
        if (const int at = galaxy::option_value_at(argc, argv, "--settings"); at > 0) args.settings = path_at(at);
        if (const int at = galaxy::option_value_at(argc, argv, "--crash-dumps"); at > 0) args.crash_dumps = path_at(at);
    }
    for (int i = 1; i + 1 < argc && mods_tool_at(argc, argv) == 0; i += 2) {
        const std::string_view key = argv[i];
        if (key == "--data") {
            args.data = path_at(i + 1);
        } else if (key == "--settings") {
            args.settings = path_at(i + 1);
        } else if (key == "--crash-dumps") {
            args.crash_dumps = path_at(i + 1);
        } else if (key == "--gpu-validation") {
            args.gpu_validation = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        } else if (key == "--console-log") {
            args.console_log = argv[i + 1][0] == '1';
        } else if (key == "--gpu-start-retry") {
            args.gpu_start_retry = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        } else if (key == "--started-again") {
            args.started_again = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        } else if (key == "--start-again-of") {
            args.start_again_of = argv[i + 1];
        } else if (key == "--hidden") {
            args.started_hidden = argv[i + 1][0] == '1';  // Windows reads its start's window instead, below
        } else if (key == "--no-focus") {
            args.no_focus = argv[i + 1][0] == '1';
        } else if (key == "--renderer") {
            const std::string_view api = argv[i + 1];
            args.renderer = api == "d3d12" ? 1u : api == "d3d11" ? 2u : api == "vulkan" ? 3u : 0u;
        } else if (key == "--timeline") {
            args.timeline = path_at(i + 1);
        } else if (key == "--extension") {
            args.extensions.push_back(path_at(i + 1));
        } else if (key == "--achievement-hook") {
            args.achievement_hook = argv[i + 1];
        } else if (key == "--rl-session") {
            args.rl_session = argv[i + 1];
        } else if (key == "--import") {
            // A file manager's file address (the Linux menu entry's %u) or a path as typed.
            const std::string address = galaxy::file_address_path(galaxy::path_text(path_at(i + 1)));
            args.imports.push_back(address.empty() ? path_at(i + 1) : galaxy::text_path(address));
        } else if (key == "--invite") {
            // Travels with the imports, so a second start hands it to the running game (galaxy/launch_payload.h).
            args.imports.push_back(galaxy::text_path(std::string(galaxy::launch_payload::kInvitePrefix) + galaxy::path_text(path_at(i + 1))));
        } else if (key == "--imports-taken") {
            imports_taken = argv[i + 1][0] == '1';
        } else if (key == "--safe-start") {
            args.safe_start = argv[i + 1][0] == '1';
        } else if (key == "--shipped-mods") {
            args.shipped_mods = path_at(i + 1);
        } else if (key == "--luma-facts") {
            args.luma_facts = path_at(i + 1);
        } else if (key == "--gpu-driver") {
            args.gpu_driver = path_at(i + 1);
        } else if (key == "--gpu-driver-library") {
            args.gpu_driver_library = argv[i + 1];
        } else if (key == "--gpu-driver-hooks") {
            args.gpu_driver_hooks = path_at(i + 1);
        } else if (key == "--mod-dev") {
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
            args.mod_dev.emplace_back(argv[i + 1]);  // desktop only: no dev mode on a phone or tablet
#endif
        } else if (key == "--dev-mode") {
            args.dev_mode = argv[i + 1][0] == '1';
        } else if (key == "--dev-session") {
            args.dev_session = path_at(i + 1);
        } else if (key == "--mandatory-mod") {
            args.mandatory_mods.push_back(path_at(i + 1));
        } else if (key == "--dev-save") {
            args.dev_save = argv[i + 1];
        } else if (key == "--seconds") {
            args.timed = std::atof(argv[i + 1]) > 0.0;
        } else if (key == "--start-check") {
            args.start_check = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        } else if (key == "--start-check-resize") {
            unsigned width = 0u;
            unsigned height = 0u;
            if (std::sscanf(argv[i + 1], "%ux%u", &width, &height) == 2 && width != 0u && height != 0u && width <= 16384u &&
                height <= 16384u) {
                gStartCheckResizeWidth = width;
                gStartCheckResizeHeight = height;
            }
        } else if (key == "--software-device") {
            args.software_device = argv[i + 1][0] == '1';
        } else if (key == "--diagnostics") {
            std::string_view unknown;
            std::uint64_t what = 0u;
            std::uint32_t rt_what = 0u;
            if (!galaxy::diagnostics_from_text(argv[i + 1], what, rt_what, args.hint_share, unknown)) {
                die("--diagnostics: %.*s is not a diagnostic's name or a value it takes (docs/using-nebula/diagnostics.md)", static_cast<int>(unknown.size()), unknown.data());
            }
            args.diagnostics |= what;
            args.rt_diagnostics |= rt_what;
        }
    }
    // A restart of a start whose window took its --import files (they were imported then).
    if (imports_taken) args.imports.clear();
#if defined(_WIN32)
    if (wide != nullptr) {
        LocalFree(wide);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    GetStartupInfoW(&startup);
    args.started_hidden = (startup.dwFlags & STARTF_USESHOWWINDOW) != 0u && startup.wShowWindow == SW_HIDE;
#endif
}

// svc_option's NEBULA_OPTION_DEV_PRESET_SAVE.
bool dev_preset_saves() {
    return gDevStart.on && gDevStart.saves == galaxy::dev_session::Saves::Preset120;
}

bool dev_mode_on() {
    return gDevStart.on;
}

}  // namespace

#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
// The Windows hosts are window programs (CMakeLists.txt nebula_host_cpu_entry): a start from Explorer, a shortcut or
// the starter has no console, and the log goes to logs/latest.log. Output a caller captures (a pipe, a file) stays as
// given. Otherwise --console-log 1 and the report modes write to the console of the terminal that started them; with
// `own` and no such terminal, to a console of their own.
void use_console(bool own) {
    const DWORD output = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (output == FILE_TYPE_PIPE || output == FILE_TYPE_DISK || output == FILE_TYPE_CHAR) return;
    if (!AttachConsole(ATTACH_PARENT_PROCESS) && !(own && AllocConsole())) return;
    FILE* stream = nullptr;
    if (_wfreopen_s(&stream, L"CONOUT$", L"w", stdout) == 0) {
        SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stdout))));
    }
    if (_wfreopen_s(&stream, L"CONOUT$", L"w", stderr) == 0) {
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stderr))));
    }
}
#endif

namespace {
// --help: the options a player or a modder gives, on stdout. The rest (test tools', the game's own restarts) are in
// docs/using-nebula/command-line-arguments.md of the source.
constexpr const char* kUsage =
    "Usage: Nebula [OPTIONS]\n"
    "A start from Nebula's shortcut or app menu entry needs no options.\n"
    "\n"
    "Game\n"
    "  --pak FILE              the game's content (game.pak)\n"
    "  --saves FOLDER          the saves folder\n"
    "  --data FOLDER           Nebula's data folder (caches, crash reports)\n"
    "  --settings FOLDER       the folder of the settings, with the mods folder beside them\n"
    "  --renderer NAME         d3d12, vulkan or d3d11 for this start (Windows)\n"
    "  --home 1                the home screen before the title screen\n"
    "  --safe-start 1          every mod off for this start only\n"
    "  --seconds N             ends the game after N seconds\n"
    "\n"
    "Mods\n"
    "  --import FILE           imports a .luma or .lumas as dropping it on the window does (repeat for more)\n"
    "  --invite TEXT           an invitation a mod reads (system.take_launch_payload); goes to a running game\n"
    "  --import-mod PATH       imports mods without starting the game, and prints the result as JSON\n"
    "  --remove-mod MOD-ID     removes an imported mod\n"
    "  --list-mods             prints the imported mods as JSON\n"
    "\n"
    "Dev Mode (LumaLink gives these when it starts the game)\n"
    "  --dev-mode 1            Dev Mode, with --dev-session\n"
    "  --dev-session FILE      the session file LumaLink wrote for this start\n"
    "  --mandatory-mod FILE    a .luma kept on and first in the list for the session (repeat for more)\n"
    "  --dev-save NAME         isolated, main or preset:120stars\n"
    "  --mod-dev MOD-ID        a mod whose reload requests the game takes (repeat for more)\n"
    "\n"
    "Checks\n"
    "  --start-check N         opens the renderer, shows N frames and exits (0: a picture was shown)\n"
    "  --module-check 1        loads the game module and exits\n"
    "  --console-log 1         the log to this terminal instead of logs/latest.log\n"
    "  --version               prints the version and exits\n"
    "  --help                  prints this and exits\n";

// --version: Nebula's version, the LumaCore version its luma/target.json gives, and the commit its build came from
// (commit.txt beside the program), each when known.
void print_version(const char* program) {
    std::error_code error;
    fs::path folder = fs::absolute(fs::path(program), error).parent_path();
#if defined(_WIN32)
    folder = fs::path(::galaxy::windows::executable_path()).parent_path();
#endif
    const auto read = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    std::string line = "Nebula " NEBULA_VERSION;
    const std::string target = read(folder / "luma" / "target.json");
    const std::size_t key = target.find("\"lumacore_api\"");
    const std::size_t open = key == std::string::npos ? std::string::npos : target.find('"', target.find(':', key));
    const std::size_t close = open == std::string::npos ? std::string::npos : target.find('"', open + 1u);
    if (close != std::string::npos && close - open < 16u) line += ", LumaCore " + target.substr(open + 1u, close - open - 1u);
    std::string commit = read(folder / "commit.txt");
    while (!commit.empty() && (commit.back() == '\n' || commit.back() == '\r' || commit.back() == ' ')) commit.pop_back();
    if (!commit.empty() && commit.size() <= 64u && commit.find_first_not_of("0123456789abcdef") == std::string::npos) {
        line += " (commit " + commit + ")";
    }
    std::printf("%s\n", line.c_str());
}
}  // namespace

int main(int argc, char** argv) {
    galaxy::luma::set_table_reader(&galaxy::modlog::check::table_rows);  // before the mods are first listed
    // The permissions no service here can serve (a capture backend this system lacks): never asked (mod_consent.h).
    galaxy::mods::set_absent_permissions(galaxy::luma_capture::absent_permissions());
    // Before any thread writes: every line of the log whole (galaxy/whole_lines.h).
    galaxy::whole_lines::install();
    // --help and --version alone: printed, and nothing else runs (no log, no crash report).
    if (argc == 2 && (std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0 || std::strcmp(argv[1], "/?") == 0 ||
                      std::strcmp(argv[1], "--version") == 0)) {
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
        use_console(false);
#endif
        if (std::strcmp(argv[1], "--version") == 0) {
            print_version(argv[0]);
        } else {
            std::fputs(kUsage, stdout);
        }
        std::fflush(stdout);
        return 0;
    }
#if !defined(_WIN32)
    gArgv = argv;
    galaxy::luma_guard::set_crash_line(crash_line_from_signal);
#endif
#if defined(_WIN32)
    // The crash watcher's own run (crash_watch.h): before anything of the game's.
    if (argc >= 4 && std::strcmp(argv[1], galaxy::crash_watch::kSwitch) == 0) {
        const int code = galaxy::crash_watch::run(argc, argv);
#if defined(NEBULA_HOST_RENDERER)
        // The game has ended (0): the Windows HDR it turned on and did not turn off goes off (render/os_hdr.h). The list's
        // path is argv[4], read wide.
        int count = 0;
        LPWSTR* wide = code == 0 ? CommandLineToArgvW(GetCommandLineW(), &count) : nullptr;
        if (wide != nullptr) {
            if (count >= 5) galaxy::render::os_hdr::restore_listed(wide[4], std::wcstoul(wide[2], nullptr, 10));
            LocalFree(wide);
        }
#endif
        return code;
    }
#endif
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER)
    // The renderer check's own run (renderer_check.h): which renderers each card runs, written out, nothing else.
    if ((argc == 2 || argc == 3) && std::strcmp(argv[1], galaxy::render::kRendererCheckSwitch) == 0) {
        if (argc == 3 && std::strcmp(argv[2], galaxy::render::kRendererCheckNoDxgi14) != 0) return 2;
        return galaxy::render::run_renderer_check(argc == 3);
    }
#endif
#if defined(NEBULA_HOST_APPLE)
    // An app has no command line: the app's own layout names the game, the saves and the module.
    galaxy::apple::launch_arguments(argc, argv);
#endif
#if defined(NEBULA_HOST_NATIVE_APPLE)
    if (const std::optional<int> code = galaxy::apple::prepare_step(argc, argv)) {
        return *code;
    }
    // The first start: the player's disc image becomes the game's data, or the player leaves.
    if (!galaxy::apple::ensure_game_data(argc, argv)) {
        return 0;
    }
#elif defined(NEBULA_HOST_APPLE) && TARGET_OS_IPHONE
    // An iPhone's or iPad's first start (platform/ios/ios_setup.mm): the game's data from Nebula's folder in the Files
    // app, or from the disc image the player chooses. The screen stays until it is done.
    if (!galaxy::ios::ensure_game_data(argc, argv)) {
        return 0;
    }
#endif
    read_launch_args(argc, argv);
    take_dev_session();
    if (galaxy::mod_support()) {
        galaxy::mods::set_dev_mods(::galaxy::launch_args().mod_dev);
        galaxy::mods::set_dev_mode(gDevStart.on);
    }
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
#if defined(NEBULA_DIAG_REPORTS)
    const bool report_mode = argc >= 2 && galaxy::diag::is_command_mode(argv[1]);
#else
    const bool report_mode = false;
#endif
    if (::galaxy::launch_args().console_log || report_mode) {
        use_console(::galaxy::launch_args().console_log);
    }
#endif
#if defined(NEBULA_DIAG_REPORTS)
    // The diagnostics report modes (--send-report and the rest): files and one HTTPS POST, nothing else, then exit.
    if (const int code = galaxy::diag::run_command_line(argc, argv); code >= 0) {
        return code;
    }
#endif
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
    // A tool's hidden start keeps off the player's data (hidden_start.h), before anything is written.
    {
        int count = 0;
        LPWSTR* const wide = CommandLineToArgvW(GetCommandLineW(), &count);
        const char* const error =
            wide != nullptr ? galaxy::host::hidden_start_error(::galaxy::launch_args().started_hidden, count, wide)
                            : (::galaxy::launch_args().started_hidden ? "cannot read the command line" : nullptr);
        if (wide != nullptr) {
            LocalFree(wide);
        }
        if (error != nullptr) {
            std::fprintf(stderr, "[hidden-start] %s\n", error);
            return 2;
        }
    }
#elif defined(NEBULA_HOST_SDL) && !defined(__ANDROID__) && !defined(NEBULA_HOST_APPLE)
    // The same on Linux and macOS, over main's own arguments.
    if (const char* const error = galaxy::host::hidden_start_error(::galaxy::launch_args().started_hidden, argc, argv)) {
        std::fprintf(stderr, "[hidden-start] %s\n", error);
        return 2;
    }
#endif
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
    if (argc >= 3 && std::strcmp(argv[1], "--crash-report") == 0) {
        return show_crash_report_dialog();
    }
    // Asked for another renderer (--renderer, else the settings' choice): its program runs in this one's place before
    // this one takes anything (hand_off_to).
#if defined(_M_X64) && defined(NEBULA_HOST_D3D12)
    {
        using galaxy::render::RendererKind;
        const unsigned given = ::galaxy::launch_args().renderer;
        const RendererKind wanted = given != 0u ? static_cast<RendererKind>(given) : galaxy::render::renderer_in_settings_file();
        if (wanted == RendererKind::kD3D11 || wanted == RendererKind::kVulkan) {
            hand_off_to(wanted, given != 0u ? "--renderer" : "the settings' renderer");
        }
    }
#endif
    if (one_game_at_a_time()) {
        return 0;
    }
    // Displays a restart handed over with Windows HDR on, or that an end the watcher missed left on (render/os_hdr.h).
    galaxy::render::os_hdr::adopt();
#elif defined(NEBULA_HOST_SDL) && !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
    if (one_game_at_a_time()) {
        return 0;
    }
#endif
#if defined(NEBULA_HOST_SDL)
    if (!galaxy::sdl::start()) {
        return 1;
    }
#endif
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
    // A player's start has nowhere to print (a shortcut with no terminal): the log goes to logs/latest.log beside the
    // settings, the last start's to previous.log. A test or a shell capturing the output to a pipe or a file keeps it.
    // The file is opened for this process to write and every other to read, write over or move: a start-again starts
    // the new process before this one has written its last lines, and the new one moves latest.log to previous.log
    // (this one's last lines go there, with the rest of its run) and opens its own. A process of a version before this
    // held the file with writing denied to others; the new one tries again until it ends (at most 2 s), and with no
    // file at all writes to NUL: the C runtime closes a stream its reopening fails, and a print to a closed stdout is a
    // fast fail (the C runtime's invalid-parameter stop), which ended every such start-again 0.13 s in, before any line
    // or crash report.
    {
        const DWORD output = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
        if (output != FILE_TYPE_PIPE && output != FILE_TYPE_DISK && !::galaxy::launch_args().console_log) {
            const fs::path settings = galaxy::runtime_settings_folder();
            std::error_code error;
            if (!settings.empty() && fs::create_directories(settings / "logs", error) | fs::is_directory(settings / "logs", error)) {
                const fs::path latest = settings / "logs" / "latest.log";
                HANDLE file = INVALID_HANDLE_VALUE;
                for (int tries = 0; tries < 100; ++tries) {
                    fs::rename(latest, settings / "logs" / "previous.log", error);
                    file = CreateFileW(latest.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) break;
                    Sleep(20);
                }
                // A window program's streams have no file until they are given one; NUL never fails to open.
                FILE* stream = nullptr;
                if (_fileno(stdout) < 0) (void)_wfreopen_s(&stream, L"NUL", L"w", stdout);
                if (_fileno(stderr) < 0) (void)_wfreopen_s(&stream, L"NUL", L"w", stderr);
                const int fd = file != INVALID_HANDLE_VALUE ? _open_osfhandle(reinterpret_cast<intptr_t>(file), _O_TEXT) : -1;
                if (fd < 0 && file != INVALID_HANDLE_VALUE) CloseHandle(file);
                if (fd >= 0) {
                    std::fflush(stdout);
                    std::fflush(stderr);
                    if (_fileno(stdout) >= 0 && _dup2(fd, _fileno(stdout)) == 0) {
                        gLogIsFile = true;
                        if (_fileno(stderr) >= 0) (void)_dup2(fd, _fileno(stderr));
                    }
                    _close(fd);
                }
            }
        }
    }
#endif
#if defined(NEBULA_HOST_RENDERER)
    // --diagnostics timeline: the frame pipeline's events (frame_timeline.h), written at exit.
    galaxy::timeline::initialize();
#endif
#if defined(NEBULA_HOST_RENDERER) && defined(_WIN32)
    // Physical-pixel DPI awareness before any window (sizes and mouse coordinates in pixels), and CRT assertion and
    // error reports to stderr instead of dialogs.
    ::galaxy::win::set_process_dpi_awareness_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX | SEM_NOGPFAULTERRORBOX);
#endif
#if defined(_WIN32)
    install_crash_reporter();
#endif
#if defined(NEBULA_HOST_RENDERER)
    if (mods_tool_at(argc, argv) > 0) {
        return run_mods_tool(argc, argv);
    }
#endif
    if (::galaxy::launch_args().started_hidden) {
        log_line("host:", "started hidden");
    }
    fs::path pak, saves, module;
    // A path in the command line: argv is in the system's code page, which cannot hold every folder name.
    const auto arg_path = [&](int index) {
#if defined(_WIN32)
        int count = 0;
        if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
            fs::path path = index < count ? fs::path(wide[index]) : fs::path(argv[index]);
            LocalFree(wide);
            return path;
        }
#endif
        return fs::path(argv[index]);
    };
    // The module beside the program for this CPU (default_module_path: x86-64-v2 on a CPU without x86-64-v3).
    const auto default_module = [&] {
#if defined(_WIN32)
        return default_module_path(arg_path(0).parent_path());
#else
        return default_module_path(fs::path(argv[0]).parent_path());
#endif
    };
    // --luma-describe <file> [--module <path>]: the module's type rows as JSON (docs/modding/reference/lumascript/the-game-by-name.md),
    // compared by the build with the generator's (tools/lumacore/compare_types.py). --luma-services <file> [--module
    // <path>]: the services catalog as JSON (luma_service_provider.h luma_services_describe), the names folder's
    // luma_services.json. No disc; the module is attached with its heap, log and fatal errors (to stderr) only, as its
    // malloc is the host's and its constructors run at attach.
    const bool describe_services = argc >= 2 && std::strcmp(argv[1], "--luma-services") == 0;
    if (argc >= 2 && (describe_services || std::strcmp(argv[1], "--luma-describe") == 0)) {
        // Exactly `<file>` or `<file> --module <path>`: anything else is said, never ignored (A-LD1).
        if (!(argc == 3 || (argc == 5 && std::strcmp(argv[3], "--module") == 0))) {
            die("usage: %s <file> [--module <path>] (docs/using-nebula/command-line-arguments.md)", argv[1]);
        }
        const fs::path out = arg_path(2);
        const fs::path from = argc == 5 ? arg_path(4) : default_module();
        load_module(from);
        static NebulaHostServices bare{};
        bare.version = NEBULA_GAME_API_VERSION;
        bare.size = sizeof(bare);
        bare.log = [](void*, const char* text) { std::fprintf(stderr, "%s\n", text); };
        bare.fatal = [](void*, const char* text) {
            std::fprintf(stderr, "luma-describe: the game module stopped: %s\n", text);
            std::fflush(stderr);
            std::_Exit(3);
        };
        bare.heap_alloc = [](void*, size_t size) -> void* { return std::malloc(size); };
        bare.heap_realloc = [](void*, void* data, size_t size) -> void* { return std::realloc(data, size); };
        bare.heap_free = [](void*, void* data) { std::free(data); };
        if (gModule.attach(&bare) != NEBULA_GAME_API_VERSION) {
            die("the game module's API version differs from the host's (%u)", NEBULA_GAME_API_VERSION);
        }
        // Both exports take the same writer: (user, text, length), the pieces in order.
        using DescribeFn = void (*)(void (*)(void*, const char*, uint32_t), void*);
        const auto describe = reinterpret_cast<DescribeFn>(
            find_symbol(gModule.module, describe_services ? "luma_services_describe" : "nebula_game_luma_describe"));
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        describe([](void* user, const char* text, uint32_t length) { static_cast<std::ofstream*>(user)->write(text, length); },
                 &file);
        file.close();
        if (!file) {
            std::fprintf(stderr, "%s: %s could not be written\n", argv[1] + 2, utf8_of(out).c_str());
            return 2;
        }
        return 0;
    }
    attach_extensions();
#if defined(NEBULA_HOST_RENDERER)
    // A test run's own stand-ins (nebula_host_extension.h), before the renderer and the mods start.
    galaxy::render::set_test_wide_scene(galaxy::extensions::wide_scene());
    galaxy::xr::set_test_runtime(galaxy::extensions::xr_runtime());
#endif
    boot_mark("main");
    log_line("Nebula Engine " NEBULA_VERSION, "\xE2\x80\x94 Copyright (C) 2026 keepvaibin");  // NOTICE
    double seconds = 0;
    [[maybe_unused]] bool benchmark = false;  // --benchmark 1: benchmark.h's run, then exit
    fs::path benchmark_out;
    [[maybe_unused]] int home = 0;  // --home 1: the home screen at the title's hold
    bool module_check = false;  // --module-check 1: the game module loads as a start would load it, then exit
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        if (key == "--pak") {
            pak = arg_path(i + 1);
        } else if (key == "--saves") {
            saves = arg_path(i + 1);
        } else if (key == "--module") {
            module = arg_path(i + 1);
        } else if (key == "--diagnostics" || key == "--timeline" || key == "--data" || key == "--settings" ||
                   key == "--crash-dumps" || key == "--gpu-validation" || key == "--console-log" ||
                   key == "--gpu-start-retry" || key == "--extension" || key == "--achievement-hook" || key == "--rl-session" || key == "--import" || key == "--invite" ||
                   key == "--imports-taken" ||
                   key == "--safe-start" || key == "--shipped-mods" || key == "--luma-facts" ||
                   key == "--mod-dev" || key == "--renderer" || key == "--started-again" ||
                   key == "--dev-mode" || key == "--dev-session" || key == "--mandatory-mod" || key == "--dev-save" ||
                   key == "--start-again-of" || key == "--hidden" || key == "--no-focus" || key == "--gpu-driver" || key == "--gpu-driver-library" ||
                   key == "--gpu-driver-hooks" || key == "--start-check-resize" || key == "--start-check" ||
                   key == "--software-device") {
            // Read above, before anything uses them.
        } else if (key == "--seconds") {
            seconds = std::atof(argv[i + 1]);
        } else if (key == "--module-check") {
            module_check = std::atoi(argv[i + 1]) != 0;
        } else if (key == "--home") {
            home = std::atoi(argv[i + 1]) != 0 ? 1 : 0;
        } else if (key == "--benchmark") {
            benchmark = std::atoi(argv[i + 1]) != 0;
        } else if (key == "--benchmark-out") {
            benchmark_out = arg_path(i + 1);
        } else {
            die("unknown option %s", key.c_str());
        }
    }
    const bool module_given = !module.empty();
    if (module_check) {
        // The package's check that the program finds its game module and the system loads it: the module a start with no
        // mod's code would load (no disc, no mods folder), through the same open_module as a start. A module that does not
        // load ends the process with the reason (die). No window, no renderer, no game files.
        if (module.empty()) module = default_module();
        std::string how;
        const fs::path chosen = galaxy::game_module::choose_with(galaxy::mod_support(), module, fs::path{}, fs::path{}, "",
                                                                 false, false, "", &how);
        load_module(chosen);
        std::printf("module check: %s loaded (%s)\n", utf8_of(chosen.filename()).c_str(), how.c_str());
        std::fflush(stdout);
        galaxy::whole_lines::flush();
        std::_Exit(0);
    }
#if defined(NEBULA_HOST_RENDERER)
    if (const unsigned frames = ::galaxy::launch_args().start_check; frames != 0u) {
        // The process ends here without the renderer's shutdown, as a game's end does (finish_and_exit).
        const int code = run_start_check(frames);
        galaxy::whole_lines::flush();
        std::_Exit(code);
    }
    if (benchmark) {
        // No save folder: the game's saves stay in memory. Straight to the title, no time limit (it quits when done).
        saves.clear();
        home = 0;
        seconds = 0;
        galaxy::bench::Options options;
        options.pak_folder = pak.parent_path();
        options.stage_file = true;
        options.out_file = benchmark_out;
        (void)galaxy::bench::start(options);
    }
    gPakFolder = pak.parent_path();
#endif
    if (pak.empty() || (saves.empty() && !benchmark)) {
        die("usage: Nebula --pak <game.pak> --saves <folder> [--module <smg_game.dll>] [--seconds N] (Nebula --help lists every option)");
    }
    if (module.empty()) {
        module = default_module();
    }
    gSaveRoot = dev_save_root(saves);
    std::error_code error;
    if (gDevStart.on) {
        const std::string said = "on; saves in " + galaxy::path_text(gSaveRoot);
        log_line("dev mode:", said.c_str());
        if (gSaveRoot != saves) {
            // The mods' own saves stay in the session's folder too: a dev session never writes a player's save.
            fs::create_directories(gSaveRoot, error);
            if (galaxy::mod_support()) galaxy::mods::set_mod_saves_folder(gSaveRoot / "mod-saves");
        }
    } else if (gDevStart.asked) {
        const std::string said = "off: " + gDevStart.why;
        log_line("dev mode:", said.c_str());
    }
    if (!open_pak(pak)) return 2;
    galaxy::luma_assets::set_store(&gPak.store);  // the assets service reads it (services/assets.md)
    galaxy::luma_audio::set_store(&gPak.store);   // and the audio service a mod's cooked sounds (services/audio.md)
    galaxy::modlog::set_check_store(&gPak.store);  // and the validator, at the start's check and at import
    boot_mark("disc opened");
    {
        // Two modules (game_module.h): the plain one unless a mod's code needs the rows. --module names the
        // rows module; the plain one is beside it. Updates imported while a mod was in use land first, as below.
        // A headless host (no NEBULA_HOST_RENDERER) is the test host: no settings folder, no player's mods, and the
        // harness's extensions hook and call by name, so it keeps the module --module names (the rows one).
#if defined(_WIN32)
        wait_for_hand_over();  // a start-again: nothing reads or writes the mods folder before the old one lets go of it
#endif
#if defined(NEBULA_HOST_RENDERER)
        fs::path mods_folder;
        const fs::path settings_folder = galaxy::runtime_settings_folder();
        // A build with no mod support makes no mods folder and reads none (galaxy/mod_support.h).
        if (galaxy::mod_support() && !settings_folder.empty()) {
            fs::create_directories(settings_folder / "mods", error);
            galaxy::mods::apply_pending_updates(settings_folder / "mods");
            galaxy::mods::name_folders_by_id(settings_folder / "mods", settings_folder / "mods.ini");
            mods_folder = settings_folder / "mods";
        }
        // The safe start is taken before the choice (and read again at the mods below): with every mod off no mod's
        // code starts, so the plain module loads; the harness's own game half stays on and keeps the rows.
        bool safe = false;
        if (!mods_folder.empty()) {
            galaxy::mods::set_mods_folder(mods_folder, settings_folder / "mods.ini", std::string(gPak.store.game_id()));
            // The mods that come with the game (LumaKit), installed or brought up to date before anything reads the
            // mods. A library among them loads only while a mod that is on needs it.
            for (const galaxy::mods::ShippedMod& mod : galaxy::mods::install_shipped_mods(shipped_mods_folder(), mods_folder)) {
                const std::string said = mod.ok ? mod.id + " " + mod.version + " installed from " + mod.file
                                                : mod.file + " was not installed: " + mod.message;
                log_line("mods:", said.c_str());
            }
            // Dev Mode's mandatory mods (--mandatory-mod): imported for this session into a hidden folder of their own,
            // the last session's cleared first; first in the list and on, never in the player's choices. One that is
            // itself a mod in development (the dev toolkit's own project, played) is left out: the project plays.
            if (gDevStart.on && !gDevStart.mandatory.empty()) {
                const fs::path session_mods = mods_folder / ".dev-mandatory";
                fs::remove_all(session_mods, error);
                fs::create_directories(session_mods, error);
                std::vector<fs::path> folders;
                for (const fs::path& file : gDevStart.mandatory) {
                    const galaxy::mods::ImportResult imported = galaxy::mods::import_mod(file, session_mods);
                    if (imported.ok && galaxy::dev_session::mandatory_played_in_place(gDevStart.session, imported.id)) {
                        fs::remove_all(session_mods / galaxy::text_path(imported.id), error);
                        const std::string said = imported.id + " is the mod being played: the project plays, not " +
                                                 galaxy::path_text(file);
                        log_line("dev mode:", said.c_str());
                        continue;
                    }
                    const std::string said = imported.ok ? "mandatory " + imported.id + " from " + galaxy::path_text(file)
                                                         : galaxy::path_text(file) + " was not loaded: " + imported.message;
                    log_line("dev mode:", said.c_str());
                    if (imported.ok) folders.push_back(session_mods / galaxy::text_path(imported.id));
                }
                galaxy::mods::set_mandatory_mods(std::move(folders));
            }
            // The placement facts the stage cook reads (a stage patch's arguments by name): where the package keeps
            // them, which is not beside the cooker in an installed game or on Android.
            fs::path facts = ::galaxy::launch_args().luma_facts;
            if (facts.empty() && !galaxy::package_directory().empty()) {
                const fs::path packaged = galaxy::package_directory() / "luma" / "smg_game.luma-placement.json";
                std::error_code facts_error;
                if (fs::is_regular_file(packaged, facts_error)) facts = packaged;
            }
            galaxy::mods::set_placement_facts(facts);
            safe = galaxy::mods::take_safe_start(safe_start_asked()) != galaxy::mods::SafeStart::kNo;
        }
        std::string why;
        const fs::path rows_module = module;
        module = galaxy::game_module::choose(rows_module, mods_folder, settings_folder / "mods.ini", std::string(gPak.store.game_id()),
                                             false, safe, is_harness_half("luma-test") ? "luma-test" : "", &why);
        galaxy::game_module::set_plain_loaded(module != rows_module);
        log_line("game module:", why.c_str());
#else
        galaxy::game_module::set_plain_loaded(false);
        log_line("game module:", "rows (headless test host)");
#endif
        boot_mark("game module chosen");
    }
    load_module(module);
    boot_mark("game module loaded");
#if defined(NEBULA_HOST_RENDERER)
    // P-283: the achievement and stat stores read now, off the game's thread; the game's unlocks, counts and reads
    // find them in memory (the Mii library is read below, before the game starts). A call that comes before the read
    // ends waits for it on the store's lock and reads no file of its own.
    galaxy::live_pause::set_benchmark_check([]() { return galaxy::bench::running(); });
    start_achievement_hook();
    start_retro_achievements(std::string(gPak.store.game_id()), pak);
    std::thread([] {
        galaxy::achievements::load();
        galaxy::stats::load();
    }).detach();
    galaxy::render::set_texture_pack_game_id(gPak.id);  // packs' and dumps' game folders: the disc's release
    if (!galaxy::bench::running()) {  // a benchmark's game has no Miis: their library is in the save folder
        // Mii import: the files in the import folder (next to the settings: any Mii files, mii_formats.h)
        // join the library before the game reads it; the settings import more while it runs.
        const fs::path settings_folder = galaxy::runtime_settings_folder();
        const fs::path import_folder = settings_folder.empty() ? fs::path{} : settings_folder / "miis";
        if (!import_folder.empty()) {
            fs::create_directories(import_folder, error);
        }
        galaxy::host::set_mii_library(mii_library_path(), console_mii_database_path(), import_folder,
                                      [](galaxy::host::MiiRecord& mii) {
                                          galaxy::host::fix_wii_mii(mii);
                                          const NebulaMii fields = nebula_mii(galaxy::host::decode_wii_mii(mii));
                                          return gModule.mii_valid(&fields) != 0u;
                                      });
        galaxy::host::load_mii_library();  // P-283: read before the game runs, which reads memory only
        std::string message;
        (void)galaxy::host::import_mii_folder(&message);
        std::fprintf(stderr, "[mii] import folder %s: %s (%u in the library)\n", utf8_of(import_folder.filename()).c_str(),
                     message.c_str(), galaxy::host::mii_library_count());
        (void)galaxy::host::take_mii_installs();  // in the file the game reads at boot
    }
#if defined(NEBULA_HOST_RENDERER)
    // The player's settings (in --settings' folder when given) before the mods: the language they choose
    // picks the mods' text (and is the game's language from then on).
    try {
        galaxy::load_runtime_settings_from_file();
    } catch (const std::exception& failure) {
        die("the settings did not load: %s", failure.what());
    }
#endif
    {
        // Mods: the mods folder next to the settings (galaxy::mods), applied before the game reads its disc.
        const fs::path settings_folder = galaxy::runtime_settings_folder();
        const std::string game_id(gPak.store.game_id());
        const galaxy::saves::SaveFolders save_folders = galaxy::saves::save_folders(std::string_view(gPak.id, 4));
        gSaveDataPath = save_folders.current;
        // A save import that stopped half way (the process ended between two of its moves) is undone first.
        if (!gSaveRoot.empty()) {
            if (const std::string recovered = galaxy::save_transfer::recover_import(gSaveRoot); !recovered.empty()) {
                log_line("saves:", recovered.c_str());
            }
        }
        if (!gSaveRoot.empty()) fs::create_directories(gSaveRoot / gSaveDataPath.substr(1), error);  // the release's own save folder
        if (!gSaveRoot.empty()) {
            galaxy::save_transfer::set_game_saves(gSaveRoot, std::string_view(gPak.id, 4));  // SAVES rows
            // The import file by file: the game module reads the picked save (nebula_save_import.h).
            galaxy::save_transfer::set_game_reader(
                reinterpret_cast<NebulaSaveImportRead>(find_symbol(gModule.module, "nebula_save_import_read")));
        }
        galaxy::luma_mods::set_save_half({kept_save_ids, kept_save_bytes, forget_save});
        if (galaxy::mod_support() && !settings_folder.empty()) {
            fs::create_directories(settings_folder / "mods", error);
            // Updates imported while their mod's folder was in use take its place before anything reads the mods.
            galaxy::mods::apply_pending_updates(settings_folder / "mods");
            galaxy::mods::name_folders_by_id(settings_folder / "mods", settings_folder / "mods.ini");
            galaxy::mods::set_mods_folder(settings_folder / "mods", settings_folder / "mods.ini", game_id);
            // The player's own list back, at the start after the one a mod's proposal had (mods.install 1.1).
            if (galaxy::mods::restore_own_stack()) log_line("mods:", "your mod list is back, as before the proposed one");
            galaxy::mods::set_mods_store_file(gPak.store_file);
            // One scan for the start, in the language played (a .luma's layers and text follow it): the mods
            // mods.ini has on give their packs and movies from the first frame, and the same list is planned. The
            // language played is one the disc or a language pack on has (a Japanese disc plays Japanese unless a
            // pack brings the chosen one): the disc's are known first, a pack's after the scan finds it.
            std::vector<std::string> game_languages = gPak.store.language_folders();
#if defined(NEBULA_HOST_RENDERER)
            galaxy::set_game_languages(game_languages);
#endif
            const auto played = [&game_id] {
                return galaxy::game_language_folder(game_id,
                                                    story_language());
            };
            const std::string scanned_in = played();
            galaxy::mods::set_played_language(scanned_in);
            std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods(game_id);
#if defined(NEBULA_HOST_RENDERER)
            galaxy::render::host_window::mods_scanned_at_start(mods);  // the player's own choices, before a safe start's
#endif
            // Safe start: every mod off for this start only (the copy planned; mods.ini stays the player's).
            if (const galaxy::mods::SafeStart safe = galaxy::mods::take_safe_start(safe_start_asked());
                safe != galaxy::mods::SafeStart::kNo) {
                log_line("mods:", safe == galaxy::mods::SafeStart::kAsked
                                      ? "safe start: every mod is off for this start"
                                      : "safe start: the last run crashed with mods on; every mod is off for this start");
                // The harness's own game half stays on (is_harness_half).
                for (galaxy::mods::ModInfo& mod : mods) {
                    if (!is_harness_half(mod.id)) mod.enabled = false;
                }
            } else {
                // The mod the last run's crash named: off for this start. Crashed at two of its starts running, it
                // stays off until the player turns it on: that is the player's choice from now (saved).
                if (const galaxy::mods::CrashedMod crashed = galaxy::mods::crashed_mod(); !crashed.id.empty()) {
                    const auto found = std::find_if(mods.begin(), mods.end(), [&crashed](const galaxy::mods::ModInfo& m) { return m.id == crashed.id; });
                    if (found != mods.end() && found->enabled) {
                        const std::string line = "the last run crashed in the mod " + crashed.id +
                                                 (crashed.twice ? ", at two of its starts running: it is off until it is turned on"
                                                                : ": it is off for this start");
                        log_line("mods:", line.c_str());
                        found->enabled = false;
                        if (crashed.twice) {
                            if (!galaxy::mods::save_mod_settings(mods)) {
                                log_line("mods:", "the mods' settings could not be saved");
                            }
#if defined(NEBULA_HOST_RENDERER)
                            // mods.ini has it off now: the MODS page's copy of the start's scan is mods.ini's, so it
                            // takes this one (the copy above was taken before; the page showed the mod on, mod test 6704).
                            else {
                                galaxy::render::host_window::mods_scanned_at_start(mods);
                            }
#endif
                        }
                    }
                }
                // A crash from here on (the cook, the packs, the game) leaves the record for the next start
                // (mod_crash.h); svc_mods_start says whether the mods' code is on.
                if (std::any_of(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& mod) { return mod.enabled; })) {
                    galaxy::mod_crash::arm(galaxy::mods::crash_file(), false);
                }
            }
            bool added_language = false;
            for (const galaxy::mods::ModInfo& mod : mods) {
                if (!mod.enabled) continue;
                for (const std::string& language : mod.languages) {
                    if (std::find(game_languages.begin(), game_languages.end(), language) == game_languages.end()) {
                        game_languages.push_back(language);
                        added_language = true;
                    }
                }
            }
#if defined(NEBULA_HOST_RENDERER)
            if (added_language) {
                galaxy::set_game_languages(game_languages);
                if (played() != scanned_in) {
                    galaxy::mods::set_played_language(played());
                    mods = galaxy::mods::scan_mods(game_id);
                }
            }
#else
            (void)added_language;
#endif
            gGameLanguages = game_languages;
            galaxy::render::set_texture_pack_mod_folders(galaxy::mods::texture_folders(mods),
                                                         galaxy::mods::texture_folder_categories_off(mods));
            galaxy::render::set_movie_mod_folders(galaxy::mods::movie_folders(mods));
#if defined(NEBULA_HOST_RENDERER)
            // svc.xr: with a mod on that uses it, a Vulkan device is made with what the headset's runtime asks for.
            // Finding such a mod loads each mod's library once more, early (on Linux its constructors run there,
            // outside the mod guard), so only where it can matter: Vulkan, and a runtime is installed (nothing loaded).
            if (galaxy::render::running_renderer() == galaxy::render::RendererKind::kVulkan && galaxy::xr::present() &&
                std::any_of(mods.begin(), mods.end(), imports_xr)) {
                galaxy::xr::expect();
            }
#endif
            prepare_mod_files(settings_folder, game_id, std::move(mods));
        }
#if defined(NEBULA_HOST_RENDERER)
        load_rt_stage_table();  // with the mods' rows, now that their store is attached
#endif
        {
            // The session's mods, for crash reports: one line each, and whether one changes the game itself.
            std::string lines;
            bool change_game = false;
            for (const galaxy::mods::ModInfo& mod : galaxy::mods::session_mods().started_with) {
                if (!mod.enabled) continue;
                std::string kinds;
                for (const auto& [on, name] : {std::pair{mod.riivolution, "Riivolution"},
                                               std::pair{mod.files || mod.loose, "game files"},
                                               std::pair{mod.textures, "textures"}, std::pair{mod.movies, "movies"}}) {
                    if (on) kinds += kinds.empty() ? name : std::string(", ") + name;
                }
                lines += "  " + mod.id + (kinds.empty() ? "" : " (" + kinds + ")") + "\n";
                change_game = change_game || mod.riivolution || mod.files || mod.loose;
            }
            galaxy::crash::set_session_mods(lines, change_game);
        }
        {
            // The game's version and its languages (the disc's and the language packs' on), which the language
            // setting offers.
            const std::vector<std::string> languages = gGameLanguages.empty() ? gPak.store.language_folders() : gGameLanguages;
            std::string list;
            for (const std::string& language : languages) list += (list.empty() ? "" : ", ") + language;
            const std::string text = game_id + " revision " + std::to_string(gPak.store.revision()) + ": " +
                                     (list.empty() ? std::string("no language folders") : list);
            log_line("disc:", text.c_str());
#if defined(NEBULA_HOST_RENDERER)
            galaxy::set_game_languages(languages);
#endif
        }
    }
#endif

    boot_mark("settings and mods");
    static NebulaHostServices services{};
    services.version = NEBULA_GAME_API_VERSION;
    services.size = sizeof(services);
    services.log = svc_log;
    services.fatal = svc_fatal;
    services.heap_alloc = [](void*, size_t size) -> void* { return std::malloc(size); };
    services.heap_realloc = [](void*, void* data, size_t size) -> void* { return std::realloc(data, size); };
    services.heap_free = [](void*, void* data) { std::free(data); };
    services.movie_frame = svc_movie_frame;
    services.presence = svc_presence;
    services.achievement = svc_achievement;
    services.achievement_date = svc_achievement_date;
    services.mod_achievement_count = svc_mod_achievement_count;
    services.mod_achievement = svc_mod_achievement;
    services.mod_achievement_unlocked = svc_mod_achievement_unlocked;
#if defined(NEBULA_HOST_RENDERER)
    // system 1.3: the settings and screenshots mods may read
    nebula_host_system::install([] {
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
        if (gHostWake != nullptr) {
            SetEvent(gHostWake);  // the window's loop looks at the settings for the new watch
        }
#endif
    });
#endif
    services.stat_add = svc_stat_add;
    services.stat_get = svc_stat_get;
    services.settings_view = svc_settings_view;
    services.benchmark_state = svc_benchmark_state;
    services.benchmark_arrival = svc_benchmark_arrival;
    services.settings_input = svc_settings_input;
    services.sharp_2d = svc_sharp_2d;
    services.button_icons = svc_button_icons;
    services.layer_2d_lines = svc_layer_2d_lines;
    services.pointer_wheel = svc_pointer_wheel;
    services.menu_finger = svc_menu_finger;
    services.galaxy_select_stage = svc_galaxy_select_stage;
    services.galaxy_select_names_wanted = svc_galaxy_select_names_wanted;
    services.galaxy_select_name = svc_galaxy_select_name;
    services.take_pause_request = svc_take_pause_request;
    services.post_register = svc_post_register;
    services.post_free = svc_post_free;
    services.video_free_bytes = svc_video_free_bytes;
    services.xr_present = svc_xr_present;
    services.xr_start = svc_xr_start;
    services.xr_stop = svc_xr_stop;
    services.xr_sample = svc_xr_sample;
    services.xr_haptic = svc_xr_haptic;
    services.output_screens = svc_output_screens;
    services.output_open = svc_output_open;
    services.output_close = svc_output_close;
    services.output_state = svc_output_state;
    services.output_change = svc_output_change;
    services.output_event = svc_output_event;
    services.output_submit = svc_output_submit;
    // A mod's request screen pauses the game as Start does (services/mods.md 9, services/save.md 8).
    galaxy::mods::set_screen_pause([] { gPauseRequest.store(true, std::memory_order_release); });
    services.test_frame_step = deterministic_mode() ? svc_test_frame_step : nullptr;
    services.mod_action_keys = svc_mod_action_keys;
    services.model_register = svc_model_register;
    services.model_free = svc_model_free;
    services.mesh_register = svc_mesh_register;
    services.mesh_free = svc_mesh_free;
    services.texture_register = svc_texture_register;
    services.texture_update = svc_texture_update;
    services.texture_free = svc_texture_free;
    services.texture_target = svc_texture_target;
    services.texture_table = svc_texture_table;
    services.material_register = svc_material_register;
    services.material_form_register = svc_material_form_register;
    services.pipeline_register = svc_pipeline_register;
    services.submit_frame = svc_submit_frame;
    services.mii_count = svc_mii_count;
    services.mii_record = svc_mii_record;
    services.mii_decode = svc_mii_decode;
    services.mii_encode = svc_mii_encode;
    services.clock_ns = svc_clock_ns;
    services.calendar_ns = svc_calendar_ns;
    services.asset_find = svc_asset_find;
    services.asset_find_game = svc_asset_find_game;
    services.asset_entry = svc_asset_entry;
    services.asset_child = svc_asset_child;
    services.asset_added_child = svc_asset_added_child;
    services.asset_read = svc_asset_read;
    services.asset_read_async = svc_asset_read_async;
    services.memory_reserve = svc_memory_reserve;
    services.state_budget = svc_state_budget;
    services.memory_commit = svc_memory_commit;
    services.memory_decommit = svc_memory_decommit;
    services.memory_release = svc_memory_release;
    services.asset_map = svc_asset_map;
    services.asset_map_private = svc_asset_map_private;
    services.asset_unmap = svc_asset_unmap;
    services.game_id = svc_game_id;
    services.frame_wait = svc_frame_wait;
    services.frame_begun = svc_frame_begun;
    services.save_request = svc_save_request;
    services.save_session = svc_save_session;
    services.achievement_register = svc_achievement_register;
    services.achievement_mod_unlock = svc_achievement_mod_unlock;
    services.achievement_by = svc_achievement_by;
    services.picture_interval_ns = svc_picture_interval_ns;
    services.load_cost = svc_load_cost;
    services.asset_read_ahead = svc_asset_read_ahead;
    services.system_setting = svc_system_setting;
    services.language_folder = svc_language_folder;
    services.text_column = svc_text_column;
    services.device_sign = svc_device_sign;
    services.screenshot_notice = svc_screenshot_notice;
    services.screenshot_card = svc_screenshot_card;
    services.retro_wanted = svc_retro_wanted;
    services.retro_frame = svc_retro_frame;
    services.retro_unlocked = svc_retro_unlocked;
    // The worker threads: threads_for the processors the process may use (galaxy::logical_cores), or a test's count.
    {
        const std::uint32_t tested = galaxy::extensions::worker_threads();
        const unsigned workers = tested != 0u ? tested - 1u : galaxy::WorkerPool::threads_for(galaxy::logical_cores());
        galaxy::configure_process_workers(workers, &worker_start);
        char text[64];
        std::snprintf(text, sizeof(text), "%u%s", workers, tested != 0u ? " (a test's)" : "");
        log_line("workers:", text);
    }
    services.parallel_for = svc_parallel_for;
    services.input_read = svc_input_read;
    services.input_control = svc_input_control;
    services.speaker_samples = svc_speaker_samples;
    services.input_players = svc_input_players;
    services.voices_setup = svc_audio_setup;
    services.voices_mix = svc_audio_mix;
    services.voices_frame = svc_audio_frame;
    services.voices_grow = svc_audio_grow;
    services.movie_audio_open = svc_movie_audio_open;
    services.movie_audio = svc_movie_audio;
    services.movie_audio_gain = svc_movie_audio_gain;
    services.movie_audio_control = svc_movie_audio_control;
    services.movie_audio_position = svc_movie_audio_position;
    services.sound_clock = svc_audio_control;
    services.home_menu = svc_home_menu;
    services.game_context = svc_game_context;
    services.app_exit = svc_app_exit;
    services.app_restart = svc_app_restart;
    services.mods_start = svc_mods_start;
    services.galaxy_travel = svc_galaxy_travel;
    services.display_extent = svc_display_extent;
    services.option = svc_option;
    services.game_stage = svc_game_stage;
#if defined(NEBULA_HOST_RENDERER)
    start_recomp_achievements(benchmark, changed_play(module_given));
#endif
#if defined(NEBULA_HOST_RENDERER)
    // The display configuration (in --settings' folder when given), loaded before the window; the settings overlay
    // reads its frame art from the game files.
    try {
        galaxy::render::load_render_config_from_file();
    } catch (const std::exception& failure) {
        die("the settings did not load: %s", failure.what());
    }
    // Discord: never from a hidden start (a test), which must leave the player's status alone.
    if (!::galaxy::launch_args().started_hidden) {
        galaxy::discord::set_enabled_provider([] { return galaxy::get_runtime_settings().discord_status; });
        galaxy::discord::start(kDiscordClientId);
    }
    const galaxy::render::RenderConfig render_config = galaxy::render::get_render_config();
    if (!galaxy::render::initialize(static_cast<int>(render_config.window_width),
                                    static_cast<int>(render_config.window_height))) {
        const std::string reason = galaxy::render::startup_failure();
        if (retry_start_for_gpu_memory(reason)) {
            finish_and_exit(true);
        }
#if defined(_WIN32) && defined(_M_X64)
        // A renderer given with --renderer never falls back.
        if (::galaxy::launch_args().renderer == 0u && galaxy::render::found_no_device()) {
            start_again_on_another_renderer(reason.c_str());
        }
#endif
        die("the renderer did not start%s%s", reason.empty() ? "" : ": ", reason.c_str());
    }
    mod_shaders_ready();
    boot_mark("renderer started");
    // While the start runs ahead, the frames' presents alone reach the screen (svc_frame_started).
    galaxy::render::set_frame_end_presents(!gBootFast.load(std::memory_order_relaxed));
    // Lives as long as the process: the game's sound services reach it until the end (its device's thread is joined
    // only by its destructor).
    gAudio = new galaxy::host::NativeGameAudio();
    // The live controls' links to the window: the mouse as the pointer, keyboard capture and controller navigation
    // while the settings overlay or the HOME Menu is open.
    galaxy::host::install_host_pointer_provider([]() noexcept {
        galaxy::host::HostPointerState state{};
        const galaxy::render::HostPointerState pointer = galaxy::render::poll_host_pointer_state();
        state.window_focused = pointer.window_focused;
        state.inside_client = pointer.inside_client;
        state.absolute_valid = pointer.absolute_valid && pointer.client_width > 1 && pointer.client_height > 1;
        state.left_button = pointer.left_button;
        state.right_button = pointer.right_button;
        state.client_x = pointer.client_x;
        state.client_y = pointer.client_y;
        state.client_width = pointer.client_width;
        state.client_height = pointer.client_height;
        state.absolute_sequence = pointer.absolute_sequence;
        state.debug_window = pointer.debug_window;
        state.fraction_x = pointer.fraction_x;
        state.fraction_y = pointer.fraction_y;
        return state;
    });
    galaxy::host::install_host_pointer_transition_provider(
        [](std::uint64_t after) noexcept { return galaxy::render::poll_host_pointer_transition(after); });
    galaxy::host::install_native_keyboard_capture_provider([]() noexcept { return galaxy::render::native_window_input_captured(); });
    galaxy::host::install_native_settings_pad_hooks(
        []() noexcept {
            // A benchmark's panel takes the pad as a menu does: B stops the run (native_settings.cpp).
            return galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible() ||
                galaxy::ui::launcher_visible() || galaxy::bench::running();
        },
        [](std::uintptr_t key) noexcept { galaxy::render::native_settings_post_key(key); });
    // A start goes straight into the game; --home 1 shows the home screen first. Its Benchmark and the settings menu's
    // Run benchmark run in the game.
    galaxy::ui::launcher_offer_benchmark(!benchmark);
    if (!benchmark) {
        galaxy::ui::benchmark_menu::set_runner(
            {start_benchmark_here, []() { return gInPlay.load(std::memory_order_relaxed); },
             []() { return galaxy::live_pause::active(); }});
        // The HDR calibration's paper white step: the player's own scene, held still, where a file is in play; else
        // (the boot, the title, the save select, the home screen: no Mario to look at) its synthetic still.
        galaxy::ui::hdr_calibration::set_scene_check([]() { return gInPlay.load(std::memory_order_relaxed); });
    }
#if defined(NEBULA_DIAG_REPORTS)
    // Send to developer, where the build has the developer's endpoint and while the device is online; What is sent where
    // the system has a viewer.
    if (galaxy::diag::uploads_enabled()) {
        galaxy::ui::benchmark_menu::Reports reports;
        reports.send = send_benchmark_report;
        reports.online = galaxy::system_online;
#if defined(NEBULA_HOST_SHOW_REPORT)
        reports.show = show_benchmark_report;
#endif
        galaxy::ui::benchmark_menu::set_reports(reports);
    }
#endif
    const bool home_screen = home == 1;
    galaxy::ui::launcher_enable(home_screen);
#if defined(NEBULA_UPDATE_CHECK)
    // The update check (update.h; off with Check for updates at start) runs while the game boots: its answer shows on the
    // home screen, else over the title when the player presses a button there (NEBULA_HOME_MENU_LAUNCHER_NOTICE). A
    // benchmark, a hidden start and a timed run check nothing.
    if (!benchmark && !::galaxy::launch_args().started_hidden && seconds <= 0) galaxy::update::begin(NEBULA_VERSION);
#endif
#endif
    if (gModule.attach(&services) != NEBULA_GAME_API_VERSION) {
        die("the game module's API version differs from the host's (%u)", NEBULA_GAME_API_VERSION);
    }
#if defined(NEBULA_HOST_RENDERER)
    {
        // A console save an earlier version (or a whole import) left, with no Nebula.sav beside it: the importer finds
        // it, and the game's first load converts it once and writes Nebula.sav (nebula_save_import.h). Every player's
        // host has the importer; the headless test host has none and reads Nebula.sav only.
        const fs::path root = !gModSaveRoot.empty() ? gModSaveRoot : gSaveRoot;
        // A mod that keeps its own saves: the SAVES rows export and import the save the game plays, never the main one.
        if (!gModSaveRoot.empty()) {
            galaxy::save_transfer::set_game_saves(gModSaveRoot, std::string_view(gPak.id, 4), true);
            log_line("saves:", "export and import use the mod's own save");
        }
        if (!root.empty() && !gSaveDataPath.empty() && !saves_half_imported()) {
            gLeftConsoleSave = galaxy::save_transfer::left_console_save(root, std::string_view(gPak.id, 4));
        }
        if (!gLeftConsoleSave.empty() && gLeftConsoleSave.size() <= UINT32_MAX) {
            galaxy::recomp::casual("An older save was brought in");
            const auto start = reinterpret_cast<NebulaSaveImportStart>(find_symbol(gModule.module, "nebula_save_import_start"));
            start(reinterpret_cast<const std::uint8_t*>(gLeftConsoleSave.data()), static_cast<std::uint32_t>(gLeftConsoleSave.size()));
            log_line("saves:", "a console save with no Nebula.sav beside it: the game converts it once at its first load");
        }
    }
#endif

    name_thread(L"Nebula Host Main");
    gFs.start();
#if !defined(NEBULA_HOST_RENDERER)
    std::thread(sound_clock_thread).detach();
#endif
#if defined(NEBULA_HOST_RENDERER)
    std::thread(input_thread).detach();
#endif
#if defined(NEBULA_HOST_SDL)
    galaxy::sdl::start_thread_sampler();
#endif
#if defined(NEBULA_HOST_RENDERER)
    // The pacing line's frame-thread work times come from the marks the frame threads make (perf_hint.h).
    galaxy::pacing::set_work_reader(&galaxy::host::perf_hint_work_cpu);
#endif
    std::thread game([] {
        name_thread(L"Nebula Game");
        galaxy::host::perf_hint_add_current_thread("game");
        galaxy::t_thread_wait_slot = &galaxy::g_game_thread_wait;
        gModule.run();
    });
#if defined(_WIN32)
    if (::galaxy::diagnosing(::galaxy::kDiagnoseProfile)) {
        game_profile::start(GetThreadId(static_cast<HANDLE>(game.native_handle())));
    }
    // The simulation thread's CPU time, reported each second (the game and everything it calls on that thread).
    HANDLE game_thread = nullptr;  // its own handle: detach() closes the thread object's
    DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(game.native_handle()), GetCurrentProcess(), &game_thread,
                    THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0);
    uint64_t game_cycles_last = 0;
    const bool trace_thread_cpu = ::galaxy::diagnosing(::galaxy::kDiagnoseThreadCpu);
    // Thread cycles count at the time-stamp counter's rate, measured here against the performance counter.
    const double tsc_hz = !trace_thread_cpu ? 0.0 : [] {
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const uint64_t t0 = __rdtsc();
        do {
            QueryPerformanceCounter(&b);
        } while (b.QuadPart - a.QuadPart < f.QuadPart / 20);
        return (double)(__rdtsc() - t0) * (double)f.QuadPart / (double)(b.QuadPart - a.QuadPart);
    }();
    const auto game_cpu_s = [game_thread]() -> double {
        FILETIME created, exited, kernel, user;
        if (game_thread == nullptr || !GetThreadTimes(game_thread, &created, &exited, &kernel, &user)) return -1.0;
        const auto ticks = [](const FILETIME& t) { return (static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        return static_cast<double>(ticks(kernel) + ticks(user)) * 1e-7;
    };
#elif defined(__APPLE__)
    const auto game_cpu_s = []() -> double { return -1.0; };
#else
    clockid_t game_clock{};
    const bool game_clock_known = pthread_getcpuclockid(game.native_handle(), &game_clock) == 0;
    const auto game_cpu_s = [game_clock, game_clock_known]() -> double {
        timespec used{};
        if (!game_clock_known || clock_gettime(game_clock, &used) != 0) return -1.0;
        return static_cast<double>(used.tv_sec) + static_cast<double>(used.tv_nsec) * 1e-9;
    };
#endif
#if !defined(_WIN32)
    const pthread_t game_handle = game.native_handle();  // read before the detach, which gives it up
#endif
    game.detach();
    boot_mark("game started");
    // The game thread's processor time as of its newest frame, for the watchdog's line.
    uint32_t cpu_at_frame = 0;
    double cpu_at_frame_s = -1.0;

    const auto end = Clock::now() + std::chrono::duration<double>(seconds > 0 ? seconds : 1e9);
    const auto watch_began = Clock::now();  // a length of time only
    galaxy::StartWatch start_watch;
    bool first_frame = false;
    uint32_t reported = 0;
    auto next_report = Clock::now() + std::chrono::seconds(1);
#if defined(_WIN32)
    // A stall (ST1): the game made no frame for kStall while in sight. Once per run, every thread's stack is dumped
    // from outside (crash_watch, nebula-hang-*.dmp beside the crash dumps), for d/tools/read_dump.py, with a report
    // (NEB-N05) beside it. A test run goes on, and the runner fails it for the stall; a player is offered a new start
    // (hang_offer). Not a stall: a debugger attached, a laptop asleep (this loop itself stopped for the time), a
    // minimised window, a graphics device being made again.
    constexpr auto kStall = std::chrono::seconds(10);
    // A mod's code that does not return is the guard's to stop, at LUMA_GUARD_STUCK_MS (10 s: the same as kStall, so the
    // two raced and a stuck mod gave a hang report as well as its GUARD). While the game's thread is inside a mod's
    // guarded code the stall waits this long in all: past the guard's stop and the next frame, and still a dump when
    // the guard never stops it.
    constexpr auto kGuardBackstop = std::chrono::milliseconds(LUMA_GUARD_STUCK_MS) + std::chrono::seconds(20);
    // A hidden test's start held on purpose for the tracer's pipelines (rt_stage.h rt_start_hold_active): a cold shader
    // cache is some seconds (vk-warm-q1: 12.5 s, read as a hang at kStall), one cold reference pass alone 20.6 s
    // (gold-ref-q1). Each pipeline the hold's threads make (rt_pipelines_made) is progress, as a frame is: the gap starts
    // again. The renderer ends a hold that has made none for kRtStartStillMost (rt_shaders.h, 60 s); the gap may be that
    // and kStall more, so a hold the renderer did not end is still dumped, and a moving one never is, however long a cold
    // cache takes (a fixed 120 s would dump a slow machine's).
#if defined(NEBULA_HOST_RENDERER)
    constexpr auto kStartStill = galaxy::render::kRtStartStillMost + kStall;
#else
    constexpr auto kStartStill = kStall;
#endif
    const auto start_held = [] {
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::rt::rt_start_hold_active();
#else
        return false;
#endif
    };
    const auto start_made = []() -> std::uint32_t {
#if defined(NEBULA_HOST_RENDERER)
        return galaxy::render::rt::rt_pipelines_made();
#else
        return 0u;
#endif
    };
    // A new graphics device after a loss is no stall while it is being made (a loaded PC's driver can take seconds,
    // N-1072), for up to kRebuild: a driver call that never returns is still one.
    constexpr auto kRebuild = std::chrono::seconds(60);
    // This loop ticks each second: a gap this long between two ticks is the machine asleep, not the game stalled.
    constexpr auto kAsleep = std::chrono::seconds(3);
    auto last_tick = Clock::now();
    galaxy::StallGap stall_gap;
    std::uint32_t stall_made = 0;  // rt_pipelines_made at the last tick, while a start's hold lasts
    bool stall_held = false;       // whether a start's hold lasted at the last tick
    auto rebuild_since = Clock::time_point{};
    bool stall_dumped = false;
#endif
#if defined(_WIN32) && defined(NEBULA_HOST_RENDERER) && !defined(NEBULA_HOST_SDL)
    gHostWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    galaxy::render::host_window::set_state_wake(gHostWake);
#endif
    while (Clock::now() < end && !gTourDone.load(std::memory_order_relaxed)) {
#if defined(NEBULA_HOST_RENDERER)
        // The window's messages, on the thread that created it. An event or a request left by another thread ends the
        // wait at once (P-281); with none, 8 ms at most: what only a pump reads (sensors, pads SDL polls) is at most that
        // old when the game reads it once a frame, and a phone's main thread wakes 125 times a second, not 250.
#if defined(NEBULA_HOST_SDL)
        galaxy::sdl::pump_events(8);
        // Out of sight, no mod hears or sees the player unless they allowed it (M-16).
        galaxy::luma_capture::set_window_hidden(galaxy::sdl::in_background(), galaxy::get_runtime_settings().capture_while_hidden);
        if (const bool away = galaxy::sdl::in_background(); away != gSuspended) {
            {
                std::lock_guard<std::mutex> lock(gSuspendLock);
                gSuspended = away;
            }
            gSuspendWake.notify_all();
            gAudio->set_paused(away);
            galaxy::sdl::set_display_clock_held(away);
            log_line("host:", away ? "suspended (out of sight)" : "resumed");
            if (away) {
                // A phone may end a suspended app without a word: the unlocks and counts waiting out their write delay
                // are written now (at most half a second on this thread).
                flush_progress_bounded(500u);
                log_line("host:", "progress flushed");
#if defined(__ANDROID__)
                // The pipeline cache too: in play it is written seldom (pipeline_workers.h), and no exit may come.
                if (!galaxy::render::save_pipelines_at_exit(1500u)) {
                    log_line("host:", "the pipeline cache was not written before the background");
                }
#endif
            }
        }
        if constexpr (galaxy::kDesktopWindow) {
            // A desktop window not in front: the player's ON LOSING FOCUS (follow_focus_loss). Minimised is in_background,
            // which holds the game above.
            const bool minimised = galaxy::sdl::in_background();
            follow_focus_loss(minimised || !galaxy::sdl::input_state().window_focused, minimised);
        }
        // The system asked for memory (Android's onTrimMemory, macOS's memory pressure): what comes back by itself goes.
        // The store's view pages return from the file cache on the next read; the C heap's free pages are new pages when
        // used again.
        if (galaxy::sdl::take_low_memory()) {
            gPak.store.release_pages();
#if defined(__ANDROID__)
            (void)mallopt(M_PURGE, 0);
#endif
            log_line("host:", "the system asked for memory: the store's pages and the C heap's free pages released");
#if defined(NEBULA_HOST_APPLE) && TARGET_OS_IPHONE
            // What the app may still take before iOS ends it (os_proc_available_memory, iOS 13): the line says how near.
            std::fprintf(stderr, "[host] memory the app may still take: %llu MB\n",
                         static_cast<unsigned long long>(os_proc_available_memory() / (1024u * 1024u)));
#endif
        }
#else
        // Until a message, a change of the window or the game's end (gHostWake), or the once-a-second report.
        {
            const auto until = std::chrono::duration_cast<std::chrono::milliseconds>(next_report - Clock::now()).count();
            // A mod's settings watch is looked at from this loop: ten times a second while one is open.
            const long long most = galaxy::luma_system::watching_settings() ? 100 : 1000;
            const DWORD wait = first_frame ? static_cast<DWORD>(std::clamp<long long>(until + 1, 0, most)) : 5u;
            MsgWaitForMultipleObjects(1, &gHostWake, FALSE, wait, QS_ALLINPUT);
        }
        // Minimised: the game and its sound stop, as on the platforms that suspend, and the renderer presents nothing of its
        // own. The game's clock starts again from the return (svc_frame_wait: no step is owed), and the device is kept, so
        // showing the window again rebuilds nothing. A covered window is not this: the game and its sound go on, and the
        // renderer alone stops presenting (RenderCore, which looks at the window itself every 100 ms).
        // A window that is not in front: the player's ON LOSING FOCUS (follow_focus_loss). In sight it is shown as one in
        // front, in-between pictures and all (PW4: a game on a second monitor dropped to 60 pictures a second when the player
        // clicked elsewhere); only minimised or covered stops the renderer's pictures, the 1 ms timer and full speed. The
        // timer is held from this thread alone (PW11).
        {
            const bool minimised_now = galaxy::render::host_window::is_minimized();
            const bool away = galaxy::render::host_window::is_background() || minimised_now;
            const bool covered = !minimised_now && galaxy::render::window_occluded();
            follow_focus_loss(away, minimised_now);
            galaxy::host::hold_high_resolution_timer(!minimised_now && !covered);
            apply_power_wish(covered, minimised_now);
        }
        const bool minimised = galaxy::render::host_window::is_minimized();
        // Out of sight, no mod hears or sees the player unless they allowed it (M-16).
        galaxy::luma_capture::set_window_hidden(minimised, galaxy::get_runtime_settings().capture_while_hidden);
        if (minimised != gSuspended) {
            galaxy::render::set_window_hidden(minimised);
            {
                std::lock_guard<std::mutex> lock(gSuspendLock);
                gSuspended = minimised;
            }
            gSuspendWake.notify_all();
            gAudio->set_paused(minimised);
            log_line("host:", minimised ? "suspended (minimised)" : "resumed");
        }
#endif
        galaxy::render::pump_messages();
        if (galaxy::render::quit_requested()) {
            break;
        }
        publish_sound_profile();
        galaxy::luma_system::poll_settings();
        if (!first_frame && gSubmissions.load(std::memory_order_relaxed) != 0u) {
            first_frame = true;
            boot_mark("first game frame");
            look_at_vendor_files();
        }
        if (Clock::now() < next_report) {
            continue;
        }
#else
        std::this_thread::sleep_until(next_report);
#endif
        next_report += std::chrono::seconds(1);
        const uint32_t frames = gGameFrames.load(std::memory_order_relaxed);
        // A start that has stopped is said, never silent: the game thread that makes no frame, and (on a Mac, where the window is
        // transparent until its first picture) a window that shows none. The window and its messages are Apple's own host's
        // (host_window_apple.mm); the SDL host on Apple (the iPhone and iPad app) has the system's launch screen instead.
        {
            bool picture_shown = true;
#if defined(NEBULA_HOST_NATIVE_APPLE)
            picture_shown = ::galaxy::launch_args().started_hidden || galaxy::apple::window_has_picture();
#endif
            const galaxy::StartWatch::Notice notice = start_watch.tick(
                std::chrono::duration<double>(Clock::now() - watch_began).count(), frames, picture_shown, gSuspended);
            const char* const inside = galaxy::g_game_thread_wait.load(std::memory_order_acquire);
            const double cpu_s = game_cpu_s();
            if (frames != cpu_at_frame || cpu_at_frame_s < 0.0 || gSuspended) {
                cpu_at_frame = frames;
                cpu_at_frame_s = cpu_s;
            }
            if (notice.log_no_frame) {
                log_line("host:", galaxy::no_frame_line(notice.no_frame_for_s, frames, inside,
                                                        cpu_s < 0.0 || cpu_at_frame_s < 0.0 ? -1.0 : cpu_s - cpu_at_frame_s,
                                                        galaxy::g_render_thread_wait.load(std::memory_order_acquire))
                                      .c_str());
#if !defined(_WIN32)
                // Its place in the code, which tells a loop in the game from a wait with no name (Windows writes a dump).
                const std::string place = galaxy::places_text(galaxy::thread_places(game_handle, std::chrono::seconds(1)));
                log_line("host:", ("the game thread is at: " + (place.empty() ? std::string("it did not answer") : place)).c_str());
#endif
            }
            if (notice.show_no_picture) {
                char text[256];
                std::snprintf(text, sizeof(text), "no picture has been shown after %.0f s (frame %u); the game thread is inside: %s",
                              galaxy::StartWatch::kNoPictureS, frames, inside != nullptr ? inside : "the game's own code, or a wait not named here");
                log_line("host:", text);
#if defined(NEBULA_HOST_NATIVE_APPLE)
                const std::string language = galaxy::host_text_language();
                const std::string body =
                    std::string(galaxy::crash::translated("Startup is taking longer than expected or has stalled. You can wait, or close the window and restart Nebula. See the log for details.", language)) +
                    "\n\n" + text;
                galaxy::apple::show_stalled_start(std::string(galaxy::crash::translated("Nebula has not rendered a frame yet", language)).c_str(),
                                                  body.c_str());
#endif
            }
#if defined(NEBULA_HOST_NATIVE_APPLE)
            // P-364: a first start's own choice of the 3D resolution, told once, on the first frame whose picture shows.
            if (galaxy::g_first_start_note.tell(picture_shown)) {
                const std::string language = galaxy::host_text_language();
                galaxy::apple::show_note(
                    std::string(galaxy::crash::translated("Nebula chose a lower 3D resolution for this Mac", language)).c_str(),
                    std::string(galaxy::crash::translated("This Mac's graphics draw the game at the display's size in points, enlarged to its pixels by FSR 1. To change it, open Settings > Graphics and set UPSCALING to OFF to choose INTERNAL RESOLUTION.", language)).c_str());
            }
#endif
        }
#if defined(_WIN32)
#if defined(NEBULA_HOST_RENDERER)
        const bool rebuilding = galaxy::render::device_rebuilding();
#else
        constexpr bool rebuilding = false;
#endif
        if (!rebuilding) {
            rebuild_since = Clock::time_point{};
        } else if (rebuild_since == Clock::time_point{}) {
            rebuild_since = Clock::now();
        }
        const auto tick = Clock::now();
        const bool slept = tick - last_tick >= kAsleep;
        last_tick = tick;
        const bool held = start_held();
        const std::uint32_t made = held ? start_made() : 0u;
        // The hold's end is progress too: it and its last pipeline fall between two looks, and the wait then read as a stall.
        const bool hold_moved = held ? made != stall_made : stall_held;
        stall_made = made;
        stall_held = held;
#if defined(NEBULA_HOST_RENDERER)
        const std::uint64_t prepared = galaxy::render::pipelines_prepared();
#else
        constexpr std::uint64_t prepared = 0u;
#endif
        const double still_s = stall_gap.tick(std::chrono::duration<double>(tick - watch_began).count(), frames, prepared,
                                              gSuspended || slept || IsDebuggerPresent() ||
                                                  (rebuilding && tick - rebuild_since < kRebuild) || hold_moved);
        const auto limit = galaxy::luma_guard::mod_code_running() ? kGuardBackstop : held ? kStartStill : kStall;
        if (!stall_dumped && gCrashing.load() == 0 && still_s >= std::chrono::duration<double>(limit).count()) {
            // A crash being written is no stall: its threads wait for the crash's dump.
            stall_dumped = true;
            // Said now, with what the stall is now; the dump is the watcher's, on a thread of its own (StallDump), so
            // this loop goes on (on Windows it is the window's: its messages stay answered while a dump takes long).
            const char* const inside = galaxy::g_game_thread_wait.load(std::memory_order_acquire);
            std::snprintf(gStallDump.facts, sizeof(gStallDump.facts), "the game made no frame for %lld s at frame %u; it was inside: %s",
                          static_cast<long long>(still_s), frames,
                          inside != nullptr ? inside : "the game's own code, or a wait not named here");
            log_line("host:", (std::string(gStallDump.facts) + "; every thread's stack is being written").c_str());
            gStallDump.asked = tick;
            gStallDump.frames_asked = frames;
            gStallDump.state.store(StallDump::kWriting, std::memory_order_release);
            std::thread([type = dump_type_for(false)] {
#if defined(NEBULA_HOST_RENDERER)
                // What led to it: the frame pipeline's last events (frame_timeline.h), before the dump, which takes long.
                (void)galaxy::timeline::dump_rolling("the watchdog");
#endif
                gStallDump.written = galaxy::crash_watch::write_dump(GetCurrentThreadId(), nullptr, type, gStallDump.path,
                                                                     std::size(gStallDump.path), &gStallDump.error,
                                                                     &gStallDump.snapshot, StallDump::kWaitMs, L"nebula-hang");
                gStallDump.answered = std::chrono::steady_clock::now();
                gStallDump.state.store(StallDump::kAnswered, std::memory_order_release);
            }).detach();
        }
        // The dump's answer: what it is and how long it took, and the game as it is now (it may have gone on meanwhile:
        // the stall was still one). Then the report and the player's choice, as before the answer.
        if (gStallDump.state.load(std::memory_order_acquire) == StallDump::kAnswered) {
            gStallDump.state.store(StallDump::kTold, std::memory_order_relaxed);
            log_line("host:", stall_dump_answer(gGameFrames.load(std::memory_order_relaxed)).c_str());
            if (gCrashing.load() == 0) {
                gather_crash_facts(galaxy::crash::Facts::Kind::Hang, gStallDump.facts);
                report_crash_facts(gStallDump.written == galaxy::crash_watch::Result::kWritten ? gStallDump.path : nullptr, false);
            }
            if (crash_dialog_wanted()) hang_offer();
        }
        if (gHangRestart.load(std::memory_order_acquire)) {
            log_line("host:", "the player chose to start again after the stall");
            finish_and_exit(true);
        }
#endif
#if defined(NEBULA_HOST_RENDERER)
        // The sound output's opening, fill and under-runs, said here rather than on its thread.
        if (const std::string note = gAudio->take_output_note(); !note.empty()) {
            log_line("host:", ("audio " + note).c_str());
        }
#endif
        if (frames != reported) {
            char text[384];
            std::snprintf(text, sizeof(text), "frame %u, file reads %u, save ops %u, sound blocks %u, sound subframes %u",
                          frames,
                          gFileReads.load(std::memory_order_relaxed), gSaveOps.load(std::memory_order_relaxed),
                          gSoundBlocks.load(std::memory_order_relaxed), gSoundSubframes.load(std::memory_order_relaxed));
#if defined(NEBULA_HOST_RENDERER)
            if (frames / galaxy::kGameStepsPerSecond % 30 == 0) {
                log_line("host:", ("jaudio " + gAudio->stats_line()).c_str());
            }
            const size_t length = std::strlen(text);
            std::snprintf(text + length, sizeof(text) - length, ", renderer frames %llu",
                          (unsigned long long)gSubmissions.load(std::memory_order_relaxed));
#endif
#if defined(_WIN32)
            if (trace_thread_cpu) {
                report_thread_cpu(tsc_hz);
            }
            ULONG64 cycles = 0;
            if (trace_thread_cpu && QueryThreadCycleTime(game_thread, &cycles)) {
                const size_t used = std::strlen(text);
                std::snprintf(text + used, sizeof(text) - used, ", game cpu %.1f ms/s",
                              (double)(cycles - game_cycles_last) * 1000.0 / tsc_hz);
                game_cycles_last = cycles;
            }
#endif
            log_line("host:", text);
            reported = frames;
        }
    }
    log_line("host:", Clock::now() < end ? "the window was closed" : "time limit reached");
#if defined(_WIN32)
    finish_stall_dump();
#endif
    // The mods' stops run on the game thread before the process ends, so a mod writes what it keeps in memory.
    galaxy::mods::quit_mods(kQuitModsWait);
    log_line("host:", ("3D scenes " + std::to_string(gSceneBegins.load(std::memory_order_relaxed))).c_str());
#if defined(NEBULA_HOST_RENDERER)
    galaxy::loss::report();
#endif
#if defined(NEBULA_HOST_RENDERER)
    galaxy::timeline::dump();
#endif
#if defined(NEBULA_HOST_RENDERER)
    // The settings menu's restart (host_window::restart_game): the window closed for it; the game starts again, as a
    // diagnostics run when it asked for one.
    if (const int wanted = galaxy::render::host_window::restart_wanted(); wanted != 0) {
        using galaxy::render::host_window::Restart;
        gRestartKind = wanted;
        if (wanted == static_cast<int>(Restart::Diagnostics)) {
            add_restart_argument("--diagnostics");
            add_restart_argument("1");
        }
        finish_and_exit(true);
    }
#if defined(NEBULA_UPDATE_CHECK) && defined(_WIN32)
    // The notice's Update: Nebula Setup installs it once the game has left.
    if (galaxy::ui::launcher_poll() == galaxy::ui::LauncherModel::kChoiceUpdate && !galaxy::update::start_setup_update()) {
        log_line("host:", "Nebula Setup could not start to install the update");
    }
#endif
#endif
    finish_and_exit(false);
}
