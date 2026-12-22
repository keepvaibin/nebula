#include "galaxy/save_files.h"

#include "galaxy/atomic_file.h"

#include <atomic>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <system_error>

namespace galaxy::saves {

bool is_plain_name(std::string_view name) noexcept {
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == std::string_view::npos;
}

std::string_view mod_file_name(std::string_view request_name) noexcept {
    if (request_name.size() <= kModFolder.size() + 1u || !request_name.starts_with(kModFolder) ||
        request_name[kModFolder.size()] != '/') {
        return {};
    }
    const std::string_view name = request_name.substr(kModFolder.size() + 1u);
    return is_plain_name(name) ? name : std::string_view{};
}

std::string_view replaced_file_name(std::string_view request_name) noexcept {
    const std::size_t head = kModFolder.size() + 1u + kReplacedFolder.size() + 1u;
    if (request_name.size() <= head || !request_name.starts_with(kModFolder) || request_name[kModFolder.size()] != '/' ||
        request_name.substr(kModFolder.size() + 1u, kReplacedFolder.size()) != kReplacedFolder ||
        request_name[head - 1u] != '/') {
        return {};
    }
    const std::string_view name = request_name.substr(head);
    return is_plain_name(name) ? name : std::string_view{};
}

SaveFolders save_folders(std::string_view code) {
    return {"/" + std::string(code)};
}

namespace {

// What this process did to each save folder and file: the stale siblings of a crash cleaned once per folder (SV6),
// and when each file's session backup was taken (SV4). Never destroyed: the save worker may use it at exit.
struct Session {
    std::mutex mutex;
    std::set<std::filesystem::path> cleaned;
    std::map<std::filesystem::path, std::chrono::steady_clock::time_point> backed_up;
};

Session& session() {
    static Session* s = new Session;
    return *s;
}

void clean_folder_once(const std::filesystem::path& folder) noexcept {
    try {
        Session& s = session();
        {
            const std::lock_guard<std::mutex> lock(s.mutex);
            if (!s.cleaned.insert(folder).second) return;
        }
        (void)io::remove_stale_temporaries(folder);
    } catch (...) {
    }
}

}  // namespace

Result read(const std::filesystem::path& folder, std::string_view name, void* buffer, std::uint32_t capacity,
            std::uint32_t* length) noexcept {
    try {
        if (!is_plain_name(name)) {
            return kFailed;
        }
        clean_folder_once(folder);
        const std::filesystem::path path = folder / std::filesystem::path(name);
        const io::ReadResult there = io::look_at_file(path);
        std::string bytes;
        const io::ReadResult got = there == io::ReadResult::Found ? io::read_file(path, bytes) : there;
        if (got != io::ReadResult::Found) {
            return got == io::ReadResult::Held ? kHeld : kNoFile;
        }
        if (bytes.size() > UINT32_MAX) {
            return kFailed;
        }
        if (length != nullptr) {
            *length = static_cast<std::uint32_t>(bytes.size());
        }
        if (bytes.size() > capacity) {
            return kTooLarge;
        }
        if (!bytes.empty()) {
            std::memcpy(buffer, bytes.data(), bytes.size());
        }
        return kDone;
    } catch (...) {
        return kFailed;
    }
}

namespace {

std::uint32_t little_u32(const unsigned char* bytes) {
    return std::uint32_t{bytes[0]} | std::uint32_t{bytes[1]} << 8 | std::uint32_t{bytes[2]} << 16 | std::uint32_t{bytes[3]} << 24;
}

// A file that begins with the same tag as the new contents and another format number (the word after the tag): a
// newer build's, or an older format the game has converted (Nebula.sav version 4, SaveDataHandler.cpp). Copied to
// <name>.v<format> before the write, once, so the two backups never rotate it out.
void keep_other_format(const std::filesystem::path& path, std::string_view contents) noexcept {
    try {
        if (contents.size() < 8) {
            return;
        }
        unsigned char head[8] = {};
        std::ifstream in(path, std::ios::binary);
        in.read(reinterpret_cast<char*>(head), sizeof(head));
        if (!in || std::memcmp(head, contents.data(), 4) != 0) {
            return;
        }
        const std::uint32_t had = little_u32(head + 4);
        if (had == little_u32(reinterpret_cast<const unsigned char*>(contents.data()) + 4)) {
            return;
        }
        in.close();
        std::filesystem::path kept = path;
        kept += ".v" + std::to_string(had);
        std::error_code error;
        if (!std::filesystem::exists(kept, error)) {
            std::filesystem::copy_file(path, kept, error);
        }
    } catch (...) {
    }
}

// A whole copy, written as a save is (atomic_file.h): a reader of `to` sees the old copy or the new, never a part.
bool copy_atomically(const std::filesystem::path& from, const std::filesystem::path& to) noexcept {
    std::string bytes;
    return io::read_file(from, bytes) == io::ReadResult::Found && io::write_file_atomically(to, bytes);
}

std::uint32_t crc32(const unsigned char* bytes, std::size_t size) {
    std::uint32_t value = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        value ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (0xEDB88320u & (0u - (value & 1u)));
    }
    return ~value;
}

// Whether the Nebula.sav at `path`, about to be written over by `contents`, is one the game would refuse as damaged: its tag, its
// length or the CRC in its header (SaveDataHandler.cpp: tag, format, CRC of all after the header, count). A file that cannot be read,
// one of a later format, and the other files written here (they have no check) are not called damaged.
bool is_damaged_save(const std::filesystem::path& path, std::string_view contents) noexcept {
    constexpr std::string_view kTag = "NBSV";
    constexpr std::size_t kHeader = 16;
    std::string had;
    if (contents.size() < kHeader || !contents.starts_with(kTag) || io::read_file(path, had) != io::ReadResult::Found) return false;
    if (had.size() < kHeader || !had.starts_with(kTag)) return true;
    const auto* const bytes = reinterpret_cast<const unsigned char*>(had.data());
    if (little_u32(bytes + 4) > little_u32(reinterpret_cast<const unsigned char*>(contents.data()) + 4)) return false;
    return little_u32(bytes + 8) != crc32(bytes + kHeader, had.size() - kHeader);
}

// SV4: the backups are spaced in time, so they guard against a mistake as well as a damaged file. <name>.1 is the
// file as it was before this session's first write over it (taken again after a day in a session that long);
// <name>.2 is <name>.1 again once that is a day newer than it, so it holds a file from a day or more before.
// A damaged save is no backup: it goes to <name>.damaged, where its files can still be looked for, and <name>.1 stays the newest whole
// one for this session.
void keep_backups(const std::filesystem::path& path, std::string_view contents) noexcept {
    try {
        Session& s = session();
        const auto now = std::chrono::steady_clock::now();
        const std::lock_guard<std::mutex> lock(s.mutex);
        const auto taken = s.backed_up.find(path);
        if (taken != s.backed_up.end() && now - taken->second < kSessionBackupRefresh) return;
        std::filesystem::path first = path;
        first += ".1";
        std::error_code error;
        if (is_damaged_save(path, contents)) {
            std::filesystem::path damaged = path;
            damaged += ".damaged";
            const bool kept = copy_atomically(path, damaged);
            std::cerr << "[saves] " << path.filename().string() << " is damaged: " << (kept ? "kept as " : "it could not be kept as ")
                      << damaged.filename().string() << ", and the backups stay\n";
            if (kept && std::filesystem::is_regular_file(first, error)) s.backed_up[path] = now;
            return;
        }
        std::filesystem::path second = path;
        second += ".2";
        if (std::filesystem::is_regular_file(first, error)) {
            std::error_code first_error, second_error;
            const auto first_time = std::filesystem::last_write_time(first, first_error);
            const bool has_second = std::filesystem::is_regular_file(second, second_error);
            const auto second_time = has_second ? std::filesystem::last_write_time(second, second_error)
                                                : std::filesystem::file_time_type{};
            if ((!has_second || (!first_error && !second_error && first_time - second_time >= kDayBackupSpacing)) &&
                !copy_atomically(first, second)) {
                std::cerr << "[saves] the day backup of " << path.filename().string() << " could not be written\n";
            }
        }
        if (copy_atomically(path, first)) {
            s.backed_up[path] = now;
        } else {
            // Not marked taken: the next write tries again.
            std::cerr << "[saves] the session backup of " << path.filename().string() << " could not be written\n";
        }
    } catch (...) {
    }
}

}  // namespace

namespace detail {

void forget_session_backups_for_tests() noexcept {
    Session& s = session();
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.backed_up.clear();
    s.cleaned.clear();
}

}  // namespace detail

Result write(const std::filesystem::path& folder, std::string_view name, const void* data, std::uint32_t size,
             Backups backups) noexcept {
    try {
        if (!is_plain_name(name)) {
            return kFailed;
        }
        clean_folder_once(folder);
        const std::string_view contents(static_cast<const char*>(data), size);
        const std::filesystem::path path = folder / std::filesystem::path(name);
        // A file that cannot be read now is not written over: what it holds is not known and no backup of it can be taken.
        std::string had;
        const io::ReadResult there = io::look_at_file(path);
        if (there == io::ReadResult::Held || (there == io::ReadResult::Found && io::read_file(path, had) == io::ReadResult::Held)) {
            return kFailed;
        }
        std::error_code error;
        if (backups == Backups::kKeep && std::filesystem::is_regular_file(path, error)) {
            keep_other_format(path, contents);
            keep_backups(path, contents);
        }
        // A player's save may be a link into a folder that is synchronised: the file it names is written, and the link stays. A mod's
        // file (no backups) is never followed out of its folder.
        const std::filesystem::path at = backups == Backups::kKeep ? io::linked_file(path) : path;
        return !at.empty() && io::write_file_atomically(at, contents) ? kDone : kFailed;
    } catch (...) {
        return kFailed;
    }
}

Result remove(const std::filesystem::path& folder, std::string_view name) noexcept {
    try {
        if (!is_plain_name(name)) {
            return kFailed;
        }
        const std::filesystem::path path = folder / std::filesystem::path(name);
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            return kNoFile;
        }
        return std::filesystem::remove(path, error) && !error ? kDone : kFailed;
    } catch (...) {
        return kFailed;
    }
}

bool wait_at_exit(const std::function<bool(std::chrono::milliseconds)>& wait_for, const std::function<ExitAnswer()>& ask,
                  std::chrono::milliseconds slice, std::chrono::milliseconds unasked) {
    std::chrono::milliseconds waited{0};
    for (;;) {
        if (wait_for(slice)) {
            return true;
        }
        waited += slice;
        switch (ask()) {
        case ExitAnswer::kQuit:
            return false;
        case ExitAnswer::kCannotAsk:
            if (waited >= unasked) {
                return false;
            }
            break;
        case ExitAnswer::kWait:
            break;
        }
    }
}

void store_status(std::int32_t* status, std::int32_t value) noexcept {
#if defined(__cpp_lib_atomic_ref)
    std::atomic_ref<std::int32_t>(*status).store(value, std::memory_order_release);
#else  // libc++ without atomic_ref (Android NDK r28): the compiler's builtin, the same release store.
    __atomic_store_n(status, value, __ATOMIC_RELEASE);
#endif
}

}  // namespace galaxy::saves
