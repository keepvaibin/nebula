#include "galaxy/atomic_file.h"
#include "galaxy/path_text.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>

namespace galaxy::io::detail {

bool parse_temporary_name(const std::filesystem::path& file_name, unsigned long long& process_id) noexcept {
    try {
        const auto& name = file_name.native();
        using Char = std::filesystem::path::value_type;
        const Char marker[] = {'.', 't', 'm', 'p', '.', 0};
        const std::size_t at = name.rfind(marker);
        if (at == std::filesystem::path::string_type::npos || at == 0u) return false;
        std::size_t i = at + 5u;
        unsigned long long pid = 0u;
        std::size_t pid_digits = 0u;
        for (; i < name.size() && name[i] >= Char('0') && name[i] <= Char('9'); ++i, ++pid_digits) {
            if (pid_digits >= 19u) return false;
            pid = pid * 10u + static_cast<unsigned long long>(name[i] - Char('0'));
        }
        if (pid_digits == 0u || i >= name.size() || name[i] != Char('.')) return false;
        ++i;
        std::size_t sequence_digits = 0u;
        for (; i < name.size() && name[i] >= Char('0') && name[i] <= Char('9'); ++i) ++sequence_digits;
        if (sequence_digits == 0u || i != name.size()) return false;
        process_id = pid;
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace galaxy::io::detail

namespace galaxy::io {
namespace {

// A write lasts milliseconds: a sibling older than this is left by a writer that is gone, whatever owns its id now.
constexpr std::chrono::hours kStaleTemporaryAge{1};

}  // namespace
}  // namespace galaxy::io

#if defined(_WIN32)

#include "galaxy/windows_api.h"

#include <algorithm>
#include <atomic>
#include <limits>

namespace galaxy::io {
namespace {

std::atomic<std::uint64_t> s_temp_sequence{0u};

std::filesystem::path make_sibling_temp_path(
    const std::filesystem::path& destination,
    std::uint64_t sequence) {
    std::wstring name = destination.filename().wstring();
    name += L".tmp.";
    name += std::to_wstring(GetCurrentProcessId());
    name += L".";
    name += std::to_wstring(sequence);
    return destination.parent_path() / name;
}

bool write_all(HANDLE file, std::string_view contents) noexcept {
    std::size_t offset = 0u;
    while (offset < contents.size()) {
        const std::size_t remaining = contents.size() - offset;
        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(
            remaining,
            std::numeric_limits<DWORD>::max()));
        DWORD written = 0u;
        if (WriteFile(
                file,
                contents.data() + offset,
                request,
                &written,
                nullptr) == FALSE ||
            written != request) {
            return false;
        }
        offset += written;
    }
    return true;
}

// Another program holds the destination open without delete sharing (a virus scanner, a backup or sync tool, an
// editor): the replace can work a moment later.
bool is_transient_replace_error(DWORD error) noexcept {
    return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED;
}

std::uint64_t file_time_value(const FILETIME& time) noexcept {
    return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32u) | time.dwLowDateTime;
}

// Whether a sibling whose name holds `pid`, last written at `written` (FILETIME units), was left by a writer that is gone.
bool writer_is_gone(unsigned long long pid, std::uint64_t written) noexcept {
    if (pid > std::numeric_limits<DWORD>::max()) return true;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        // A process this user may not query exists; every other refusal means no such process.
        return GetLastError() != ERROR_ACCESS_DENIED;
    }
    bool gone = false;
    DWORD code = 0u;
    if (GetExitCodeProcess(process, &code) != FALSE && code != STILL_ACTIVE) {
        gone = true;
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!gone && GetProcessTimes(process, &created, &exited, &kernel, &user) != FALSE &&
        file_time_value(created) > written) {
        // The id was given to a process that started after the sibling was written.
        gone = true;
    }
    CloseHandle(process);
    return gone;
}

}  // namespace

bool write_file_atomically(
    const std::filesystem::path& destination,
    std::string_view contents) noexcept {
    return detail::write_file_atomically_with_hooks(destination, contents, {});
}

bool detail::write_file_atomically_with_collision_hook(
    const std::filesystem::path& destination,
    std::string_view contents,
    void (*on_collision)(void*),
    void* user) noexcept {
    AtomicWriteHooks hooks;
    hooks.on_collision = on_collision;
    hooks.user = user;
    return write_file_atomically_with_hooks(destination, contents, hooks);
}

bool detail::write_file_atomically_with_hooks(
    const std::filesystem::path& destination,
    std::string_view contents,
    const AtomicWriteHooks& hooks) noexcept {
    std::filesystem::path temporary;
    HANDLE file = INVALID_HANDLE_VALUE;
    bool owns_temporary = false;
    try {
        if (destination.empty() || destination.filename().empty() || writes_held(destination)) {
            return false;
        }

        std::error_code error;
        const std::filesystem::path parent = destination.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, error);
            if (error) {
                return false;
            }
        }

        for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
            const std::uint64_t sequence =
                s_temp_sequence.fetch_add(1u, std::memory_order_relaxed) + 1u;
            temporary = make_sibling_temp_path(destination, sequence);
            file = CreateFileW(
                temporary.c_str(),
                GENERIC_WRITE,
                0u,
                nullptr,
                CREATE_NEW,
                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH,
                nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                owns_temporary = true;
                break;
            }
            const DWORD create_error = GetLastError();
            if (create_error != ERROR_FILE_EXISTS &&
                create_error != ERROR_ALREADY_EXISTS) {
                return false;
            }
            if (hooks.on_collision != nullptr) {
                hooks.on_collision(hooks.user);
            }
        }
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }

        bool ready_to_replace = write_all(file, contents);
        // The destination takes the sibling's attributes: clear the temporary one before the flush writes them.
        FILE_BASIC_INFO basic{};
        basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        const bool attribute_cleared =
            SetFileInformationByHandle(file, FileBasicInfo, &basic, sizeof(basic)) != FALSE;
        if (ready_to_replace && FlushFileBuffers(file) == FALSE) {
            ready_to_replace = false;
        }
        if (CloseHandle(file) == FALSE) {
            ready_to_replace = false;
        }
        file = INVALID_HANDLE_VALUE;
        if (ready_to_replace && !attribute_cleared &&
            SetFileAttributesW(temporary.c_str(), FILE_ATTRIBUTE_NORMAL) == FALSE) {
            // A file system that keeps no attributes by handle or by name: the saved file must not stay marked
            // temporary, so the destination is left as it was.
            ready_to_replace = false;
        }

        bool replaced = false;
        if (ready_to_replace) {
            for (unsigned retry = 0u;; ++retry) {
                if (MoveFileExW(
                        temporary.c_str(),
                        destination.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE) {
                    replaced = true;
                    break;
                }
                const DWORD move_error = GetLastError();
                if (retry >= kReplaceRetries || !is_transient_replace_error(move_error)) {
                    break;
                }
                if (hooks.on_replace_retry != nullptr) {
                    hooks.on_replace_retry(hooks.user, retry + 1u, move_error);
                }
                Sleep(kReplaceRetryDelayMs);
            }
        }
        if (!replaced) {
            (void)DeleteFileW(temporary.c_str());
        }
        return replaced;
    } catch (...) {
        if (file != INVALID_HANDLE_VALUE) {
            (void)CloseHandle(file);
        }
        if (owns_temporary) {
            (void)DeleteFileW(temporary.c_str());
        }
        return false;
    }
}

ReadResult read_file(const std::filesystem::path& path, std::string& contents, std::error_code* why) noexcept {
    contents.clear();
    if (why != nullptr) why->clear();
    if (path.empty()) return ReadResult::Missing;
    for (unsigned retry = 0u;; ++retry) {
        DWORD error = ERROR_SUCCESS;
        try {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (file == INVALID_HANDLE_VALUE) {
                error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ReadResult::Missing;
            } else {
                bool ok = true;
                LARGE_INTEGER size{};
                if (GetFileSizeEx(file, &size) == FALSE) {
                    ok = false;
                    error = GetLastError();
                } else if (size.QuadPart < 0 || static_cast<unsigned long long>(size.QuadPart) > kReadLimitBytes) {
                    ok = false;
                    error = ERROR_FILE_TOO_LARGE;
                } else {
                    contents.resize(static_cast<std::size_t>(size.QuadPart));
                    std::size_t offset = 0u;
                    // To the end, which may have moved since the size was taken.
                    for (;;) {
                        if (offset == contents.size()) {
                            if (contents.size() >= kReadLimitBytes) {
                                ok = false;
                                error = ERROR_FILE_TOO_LARGE;
                                break;
                            }
                            contents.resize(contents.size() + 4096u);
                        }
                        DWORD got = 0u;
                        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(contents.size() - offset, 1u << 20u));
                        if (ReadFile(file, contents.data() + offset, request, &got, nullptr) == FALSE) {
                            ok = false;
                            error = GetLastError();
                            break;
                        }
                        if (got == 0u) break;
                        offset += got;
                    }
                    contents.resize(ok ? offset : 0u);
                }
                CloseHandle(file);
                if (ok) return ReadResult::Found;
                contents.clear();
            }
        } catch (...) {
            contents.clear();
            error = ERROR_NOT_ENOUGH_MEMORY;
        }
        if (retry >= kReadRetries) {
            if (why != nullptr) *why = std::error_code(static_cast<int>(error), std::system_category());
            return ReadResult::Held;
        }
        Sleep(kReadRetryStepMs * (retry + 1u));
    }
}

ReadResult look_at_file(const std::filesystem::path& path, std::error_code* why) noexcept {
    if (why != nullptr) why->clear();
    if (path.empty()) return ReadResult::Missing;
    for (unsigned retry = 0u;; ++retry) {
        std::error_code error;
        try {
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) == FALSE) {
                const DWORD failed = GetLastError();
                if (failed == ERROR_FILE_NOT_FOUND || failed == ERROR_PATH_NOT_FOUND || failed == ERROR_INVALID_NAME) {
                    return ReadResult::Missing;
                }
                error.assign(static_cast<int>(failed), std::system_category());
            } else if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u) {
                return (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u ? ReadResult::Missing : ReadResult::Found;
            } else {
                // A link, or a file a cloud program keeps: what it names.
                const std::filesystem::file_status status = std::filesystem::status(path, error);
                if (status.type() == std::filesystem::file_type::not_found) return ReadResult::Missing;
                if (!error) return std::filesystem::is_regular_file(status) ? ReadResult::Found : ReadResult::Missing;
            }
        } catch (...) {
            error.assign(ERROR_NOT_ENOUGH_MEMORY, std::system_category());
        }
        if (retry >= kReadRetries) {
            if (why != nullptr) *why = error;
            return ReadResult::Held;
        }
        Sleep(kReadRetryStepMs * (retry + 1u));
    }
}

std::size_t remove_stale_temporaries(const std::filesystem::path& folder) noexcept {
    std::size_t removed = 0u;
    try {
        FILETIME now_time{};
        GetSystemTimeAsFileTime(&now_time);
        const std::uint64_t now = file_time_value(now_time);
        constexpr std::uint64_t kTicksPerSecond = 10'000'000u;
        const std::uint64_t stale_ticks =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(kStaleTemporaryAge).count()) *
            kTicksPerSecond;
        const DWORD self = GetCurrentProcessId();
        FILETIME self_created{}, exited{}, kernel{}, user{};
        const bool self_times = GetProcessTimes(GetCurrentProcess(), &self_created, &exited, &kernel, &user) != FALSE;

        std::error_code error;
        std::filesystem::directory_iterator it(folder, error);
        if (error) return 0u;
        for (const std::filesystem::directory_iterator end; it != end; it.increment(error)) {
            if (error) break;
            const std::filesystem::path path = it->path();
            unsigned long long pid = 0u;
            if (!detail::parse_temporary_name(path.filename(), pid)) continue;
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) == FALSE) continue;
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) continue;
            const std::uint64_t written = file_time_value(data.ftLastWriteTime);
            bool stale = now > written && now - written > stale_ticks;
            if (!stale && pid == self) {
                // This process's id, written before it started: a process gone before it had the id.
                stale = self_times && written < file_time_value(self_created);
            } else if (!stale) {
                stale = writer_is_gone(pid, written);
            }
            if (stale && DeleteFileW(path.c_str()) != FALSE) {
                ++removed;
            }
        }
    } catch (...) {
    }
    return removed;
}

}  // namespace galaxy::io

#else

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <limits>
#include <thread>

namespace galaxy::io {
namespace {

std::atomic<std::uint64_t> s_temp_sequence{0u};
// Taken when the library loads, with the process: this process's own siblings written before it are a gone process's.
const std::filesystem::file_time_type s_process_start = std::filesystem::file_time_type::clock::now();

std::filesystem::path make_sibling_temp_path(
    const std::filesystem::path& destination,
    std::uint64_t sequence) {
    std::string name = galaxy::path_text(destination.filename());
    name += ".tmp.";
    name += std::to_string(getpid());
    name += ".";
    name += std::to_string(sequence);
    return destination.parent_path() / name;
}

bool write_all(int file, std::string_view contents) noexcept {
    std::size_t offset = 0u;
    while (offset < contents.size()) {
        const ssize_t written = write(file, contents.data() + offset, contents.size() - offset);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

bool process_exists(unsigned long long pid) noexcept {
    if (pid == 0u || pid > static_cast<unsigned long long>(std::numeric_limits<pid_t>::max())) return false;
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
}

}  // namespace

bool write_file_atomically(
    const std::filesystem::path& destination,
    std::string_view contents) noexcept {
    return detail::write_file_atomically_with_hooks(destination, contents, {});
}

bool detail::write_file_atomically_with_collision_hook(
    const std::filesystem::path& destination,
    std::string_view contents,
    void (*on_collision)(void*),
    void* user) noexcept {
    AtomicWriteHooks hooks;
    hooks.on_collision = on_collision;
    hooks.user = user;
    return write_file_atomically_with_hooks(destination, contents, hooks);
}

bool detail::write_file_atomically_with_hooks(
    const std::filesystem::path& destination,
    std::string_view contents,
    const AtomicWriteHooks& hooks) noexcept {
    std::filesystem::path temporary;
    int file = -1;
    bool owns_temporary = false;
    try {
        if (destination.empty() || destination.filename().empty() || writes_held(destination)) {
            return false;
        }

        std::error_code error;
        const std::filesystem::path parent = destination.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, error);
            if (error) {
                return false;
            }
        }

        for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
            const std::uint64_t sequence =
                s_temp_sequence.fetch_add(1u, std::memory_order_relaxed) + 1u;
            temporary = make_sibling_temp_path(destination, sequence);
            file = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            if (file >= 0) {
                owns_temporary = true;
                break;
            }
            if (errno != EEXIST) {
                return false;
            }
            if (hooks.on_collision != nullptr) {
                hooks.on_collision(hooks.user);
            }
        }
        if (file < 0) {
            return false;
        }

        bool ready_to_replace = write_all(file, contents) && fsync(file) == 0;
        if (close(file) != 0) {
            ready_to_replace = false;
        }
        file = -1;

        // rename replaces the destination atomically (an open destination never refuses it, so it is not retried);
        // syncing the folder makes the new name durable.
        const bool replaced = ready_to_replace && rename(temporary.c_str(), destination.c_str()) == 0;
        if (replaced) {
            const int folder = open(parent.empty() ? "." : parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (folder >= 0) {
                (void)fsync(folder);
                (void)close(folder);
            }
        } else {
            (void)unlink(temporary.c_str());
        }
        return replaced;
    } catch (...) {
        if (file >= 0) {
            (void)close(file);
        }
        if (owns_temporary) {
            (void)unlink(temporary.c_str());
        }
        return false;
    }
}

ReadResult read_file(const std::filesystem::path& path, std::string& contents, std::error_code* why) noexcept {
    contents.clear();
    if (why != nullptr) why->clear();
    if (path.empty()) return ReadResult::Missing;
    for (unsigned retry = 0u;; ++retry) {
        int error = 0;
        try {
            const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (file < 0) {
                error = errno;
                if (error == ENOENT || error == ENOTDIR) return ReadResult::Missing;
            } else {
                bool ok = true;
                char buffer[65536];
                for (;;) {
                    const ssize_t got = read(file, buffer, sizeof(buffer));
                    if (got < 0 && errno == EINTR) continue;
                    if (got < 0) {
                        ok = false;
                        error = errno;
                        break;
                    }
                    if (contents.size() + static_cast<std::size_t>(got) > kReadLimitBytes) {
                        ok = false;
                        error = EFBIG;
                        break;
                    }
                    if (got == 0) break;
                    contents.append(buffer, static_cast<std::size_t>(got));
                }
                (void)close(file);
                if (ok) return ReadResult::Found;
                contents.clear();
            }
        } catch (...) {
            contents.clear();
            error = ENOMEM;
        }
        if (retry >= kReadRetries) {
            if (why != nullptr) *why = std::error_code(error, std::generic_category());
            return ReadResult::Held;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kReadRetryStepMs * (retry + 1u)));
    }
}

ReadResult look_at_file(const std::filesystem::path& path, std::error_code* why) noexcept {
    if (why != nullptr) why->clear();
    if (path.empty()) return ReadResult::Missing;
    for (unsigned retry = 0u;; ++retry) {
        struct stat facts {};
        if (stat(path.c_str(), &facts) == 0) return S_ISREG(facts.st_mode) ? ReadResult::Found : ReadResult::Missing;
        const int error = errno;
        if (error == ENOENT || error == ENOTDIR) return ReadResult::Missing;
        if (retry >= kReadRetries) {
            if (why != nullptr) *why = std::error_code(error, std::generic_category());
            return ReadResult::Held;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kReadRetryStepMs * (retry + 1u)));
    }
}

std::size_t remove_stale_temporaries(const std::filesystem::path& folder) noexcept {
    std::size_t removed = 0u;
    try {
        const auto now = std::filesystem::file_time_type::clock::now();
        const unsigned long long self = static_cast<unsigned long long>(getpid());
        std::error_code error;
        std::filesystem::directory_iterator it(folder, error);
        if (error) return 0u;
        for (const std::filesystem::directory_iterator end; it != end; it.increment(error)) {
            if (error) break;
            const std::filesystem::path path = it->path();
            unsigned long long pid = 0u;
            if (!detail::parse_temporary_name(path.filename(), pid)) continue;
            std::error_code status_error;
            if (!std::filesystem::is_regular_file(it->symlink_status(status_error)) || status_error) continue;
            const auto written = std::filesystem::last_write_time(path, status_error);
            if (status_error) continue;
            bool stale = now - written > kStaleTemporaryAge;
            if (!stale && pid == self) {
                stale = written < s_process_start;
            } else if (!stale) {
                stale = !process_exists(pid);
            }
            std::error_code remove_error;
            if (stale && std::filesystem::remove(path, remove_error) && !remove_error) {
                ++removed;
            }
        }
    } catch (...) {
    }
    return removed;
}

}  // namespace galaxy::io

#endif

namespace galaxy::io {

void patiently(Patience& patience, std::error_code& error, const std::function<void(std::error_code&)>& act) {
    for (std::chrono::milliseconds step{50};; step += std::chrono::milliseconds(50)) {
        error.clear();
        act(error);
#if defined(_WIN32)
        const bool held = error.category() == std::system_category() &&
                          (error.value() == ERROR_SHARING_VIOLATION || error.value() == ERROR_LOCK_VIOLATION ||
                           error.value() == ERROR_ACCESS_DENIED);
        if (!held || patience.left <= std::chrono::milliseconds::zero()) return;
        const std::chrono::milliseconds wait = std::min(step, patience.left);
        patience.left -= wait;
        std::this_thread::sleep_for(wait);
#else
        (void)patience;
        return;
#endif
    }
}

void move_path(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& error, Patience& patience) {
    patiently(patience, error, [&](std::error_code& said) { std::filesystem::rename(from, to, said); });
}

void move_path(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& error) {
    Patience patience;
    move_path(from, to, error, patience);
}

std::filesystem::path linked_file(std::filesystem::path path) noexcept {
    try {
        for (int links = 0; links < 32; ++links) {
            std::error_code error;
            if (std::filesystem::symlink_status(path, error).type() != std::filesystem::file_type::symlink) return path;
            const std::filesystem::path to = std::filesystem::read_symlink(path, error);
            if (error) return {};
            path = to.is_absolute() ? to : path.parent_path() / to;
        }
    } catch (...) {
    }
    return {};
}

namespace {

// The files whose writes are held. Never destroyed: a store's writer may run at exit.
struct Unwritten {
    std::mutex mutex;
    std::set<std::filesystem::path> files;
};

Unwritten& unwritten() {
    static Unwritten* const held = new Unwritten;
    return *held;
}

}  // namespace

ReadResult read_checked(const std::filesystem::path& path, std::string& contents,
                        const std::function<bool(std::string_view)>& sound, std::error_code* why) noexcept {
    const ReadResult result = read_file(path, contents, why);
    if (result != ReadResult::Found) return result;
    try {
        return sound(contents) ? ReadResult::Found : ReadResult::Damaged;
    } catch (...) {
        return ReadResult::Damaged;
    }
}

std::filesystem::path keep_damaged(const std::filesystem::path& path, std::string_view contents) noexcept {
    try {
        std::filesystem::path kept;
        for (int number = 1; number <= 9; ++number) {
            kept = path;
            kept += number == 1 ? std::string(".damaged") : ".damaged-" + std::to_string(number);
            std::string there;
            const ReadResult result = read_file(kept, there);
            if (result == ReadResult::Found && there == contents) return kept;
            if (result == ReadResult::Missing) break;
        }
        return write_file_atomically(kept, contents) ? kept : std::filesystem::path();
    } catch (...) {
        return {};
    }
}

void hold_writes(const std::filesystem::path& path) noexcept {
    try {
        const std::lock_guard<std::mutex> lock(unwritten().mutex);
        unwritten().files.insert(path.lexically_normal());
    } catch (...) {
    }
}

void allow_writes(const std::filesystem::path& path) noexcept {
    try {
        const std::lock_guard<std::mutex> lock(unwritten().mutex);
        unwritten().files.erase(path.lexically_normal());
    } catch (...) {
    }
}

bool writes_held(const std::filesystem::path& path) noexcept {
    try {
        const std::lock_guard<std::mutex> lock(unwritten().mutex);
        return !unwritten().files.empty() && unwritten().files.contains(path.lexically_normal());
    } catch (...) {
        return false;
    }
}

}  // namespace galaxy::io
