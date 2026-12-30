// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mod import (mod_import.h): libarchive (third_party/archive) reads the archives.

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif
#include "galaxy/atomic_file.h"
#include "galaxy/path_text.h"

#include "galaxy/mod_import.h"
#include "galaxy/mod_archive_formats.h"

#include "galaxy/luma.h"
#include "galaxy/mods.h"
#include "galaxy/mod_consent.h"
#include "galaxy/dolphin_pack.h"
#include "galaxy/texture_categories.h"

#include "../../crates/nebula-import/include/nebula_switch.h"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <system_error>

#if defined(_WIN32)
#include <shellapi.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace galaxy::mods {
namespace fs = std::filesystem;

namespace detail {
void (*g_import_file_closed)(const std::filesystem::path& file) = nullptr;
std::uintmax_t (*g_import_file_size)(const std::filesystem::path& file, std::error_code& error) = nullptr;
}

namespace {

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

std::string utf8(const fs::path& path) {
    return galaxy::path_text(path);
}

fs::path from_utf8(const std::string& text) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

// A folder name from a file or folder name: no characters a file system refuses, no trailing dots or spaces.
std::string folder_name(std::string name) {
    std::string out;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        out.push_back(u < 32u || std::strchr("<>:\"/\\|?*", c) != nullptr ? '_' : c);
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    if (out.empty()) return "Mod";
    // The packs' own folder (packs_folder) is never a mod's.
    if (lower(out) == "packs") return "packs-mod";
    // A name the system keeps for a device (CON, NUL.arc...) can't be a folder.
    return safe_path_part(out) ? out : "_" + out;
}

// Files a system leaves in folders and archives, never part of a mod.
bool system_clutter(const std::string& name) {
    const std::string n = lower(name);
    return n == "thumbs.db" || n == "desktop.ini" || n == ".ds_store" || n == "__macosx" || n.starts_with("._");
}

// Past these an archive is refused: counted as extracted, since a header's sizes can lie. Texture packs reach tens of
// gigabytes and a hundred thousand files.
constexpr std::uint64_t kImportByteLimit = std::uint64_t{256} << 30u;
constexpr std::uint64_t kImportEntryLimit = 1000000u;
// Free space an import leaves on the disk, for the system and the game (M-143).
constexpr std::uint64_t kFreeReserve = std::uint64_t{1} << 30u;
// A few megabytes of xz or deflate can stand for tens of gigabytes (M-143): past kRatioFree unpacked, an archive gives
// at most kRatioMost bytes for each byte of it read. Packed game files and textures stay far below.
constexpr std::uint64_t kRatioFree = std::uint64_t{64} << 20u;
constexpr std::uint64_t kRatioMost = 200u;

// What an import may write into `staging`: the disk's free space less kFreeReserve, and never past kImportByteLimit;
// the limit alone when the disk does not say.
std::uint64_t import_room(const fs::path& staging) {
    std::error_code error;
    const fs::space_info space = fs::space(staging, error);
    if (error) return kImportByteLimit;
    return std::min(kImportByteLimit, space.available > kFreeReserve ? space.available - kFreeReserve : 0u);
}

// An entry's path inside the staging folder; empty when it would leave it (absolute, a drive, `..`), names nothing, or is
// clutter. `harmless` (optional): whether an empty answer is one of the last two.
fs::path safe_relative(std::string name, bool* harmless = nullptr) {
    if (harmless != nullptr) *harmless = false;
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.empty() || name.front() == '/') return {};
    fs::path out;
    bool clutter = false;
    std::size_t at = 0;
    while (at <= name.size()) {
        const std::size_t slash = std::min(name.find('/', at), name.size());
        const std::string part = name.substr(at, slash - at);
        at = slash + 1u;
        if (part.empty() || part == ".") continue;
        if (!safe_path_part(part)) return {};
        clutter = clutter || system_clutter(part);
        out /= from_utf8(part);
    }
    if (harmless != nullptr) *harmless = clutter || out.empty();
    return clutter ? fs::path() : out;
}

// An entry's name fit to show: control characters as '?', at most 120 bytes, cut between characters.
std::string shown_name(std::string name) {
    for (char& c : name) {
        if (static_cast<unsigned char>(c) < 0x20u || c == '\x7f') c = '?';
    }
    if (name.size() > 120u) {
        std::size_t end = 120u;
        while (end > 0u && (static_cast<unsigned char>(name[end]) & 0xC0u) == 0x80u) --end;
        name.resize(end);
        name += "...";
    }
    return name;
}

// A file an import wrote, closed: what the disk holds is what was written. The last of a stream's bytes reach the system
// at its close, so a disk that ran full shows there or in the file's size, never in the writes before it (M-18).
bool whole_after_close(std::ofstream& out, const fs::path& file, std::uint64_t written) {
    out.close();
    if (out.fail()) return false;
    if (detail::g_import_file_closed != nullptr) detail::g_import_file_closed(file);
    std::error_code error;
    const std::uintmax_t size = fs::file_size(file, error);
    return !error && size == written;
}

#if defined(_WIN32)

// Every file under `root` written to the disk itself: each one's data handed to it, then one flush of the disk's own
// cache with the last (NtFlushBuffersFileEx with FLUSH_FLAGS_NO_SYNC, which a texture pack of a hundred thousand files
// needs: a full flush for each would take minutes). False when one could not be written.
bool on_the_disk(const fs::path& root) {
    struct StatusBlock {
        void* status;
        ULONG_PTR information;
    };
    using FlushEx = LONG(NTAPI*)(HANDLE, ULONG, void*, ULONG, StatusBlock*);
    constexpr ULONG kNoSync = 2u;
    static const FlushEx flush_ex = [] {
        const HMODULE system = GetModuleHandleW(L"ntdll.dll");
        return system == nullptr ? nullptr
                                 : reinterpret_cast<FlushEx>(reinterpret_cast<void*>(GetProcAddress(system, "NtFlushBuffersFileEx")));
    }();
    const auto flush = [&](const fs::path& file, bool disk) {
        HANDLE handle = INVALID_HANDLE_VALUE;
        // A program that looks at new files (a virus check) may hold one for a moment.
        for (int tries = 0; tries < 20; ++tries) {
            handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) break;
            Sleep(25);
        }
        if (handle == INVALID_HANDLE_VALUE) {
            // A file copied with its read-only mark takes no write handle; its size was compared.
            const DWORD attributes = GetFileAttributesW(file.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0u;
        }
        bool done = false;
        if (!disk && flush_ex != nullptr) {
            StatusBlock block{};
            done = flush_ex(handle, kNoSync, nullptr, 0u, &block) >= 0;
        }
        done = done || FlushFileBuffers(handle) != FALSE;
        CloseHandle(handle);
        return done;
    };
    std::error_code error;
    fs::path last;
    for (auto it = fs::recursive_directory_iterator(root, error); !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code kind;
        if (!it->is_regular_file(kind)) continue;
        if (!last.empty() && !flush(last, false)) return false;
        last = it->path();
    }
    return !error && (last.empty() || flush(last, true));
}

// Windows keeps a folder's names in its file system's own log: nothing to ask for.
void names_on_the_disk(const fs::path&) {}

#else

bool flush_path(const fs::path& path, bool folder) {
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | (folder ? O_DIRECTORY : 0));
    if (file < 0) return false;
    const bool done = ::fsync(file) == 0 || (folder && (errno == EINVAL || errno == ENOTSUP));
    ::close(file);
    return done;
}

bool on_the_disk(const fs::path& root) {
#if defined(__linux__) && (!defined(__ANDROID__) || __ANDROID_API__ >= 28)
    // The file system as a whole, once: a texture pack may hold a hundred thousand files. (Android has syncfs from
    // API 28; a build for an older one flushes each file, below.)
    const int folder = ::open(root.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (folder < 0) return false;
    const bool done = ::syncfs(folder) == 0;
    ::close(folder);
    return done;
#else
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(root, error); !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code kind;
        const bool folder = it->is_directory(kind);
        if ((folder || it->is_regular_file(kind)) && !flush_path(it->path(), folder)) return false;
    }
    return !error && flush_path(root, true);
#endif
}

// A rename in `folder` kept across a power cut.
void names_on_the_disk(const fs::path& folder) {
    (void)flush_path(folder, true);
}

#endif

constexpr const char* kDiskRefused = "CANNOT WRITE THE MOD TO THE DISK. IS THE DISK FULL?";

unsigned long long process_id() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<unsigned long long>(getpid());
#endif
}

// Whether the run with that process id is still going (its import may be too).
bool process_running(unsigned long long id) {
#if defined(_WIN32)
    if (id > 0xFFFFFFFFull) return false;
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(id));
    if (process == nullptr) return GetLastError() == ERROR_ACCESS_DENIED;
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
#else
    if (id == 0u || id > static_cast<unsigned long long>(std::numeric_limits<pid_t>::max())) return false;
    return kill(static_cast<pid_t>(id), 0) == 0 || errno == EPERM;
#endif
}

fs::path staging_folder(const fs::path& mods_folder, const std::string& id) {
    static std::atomic<unsigned> counter{0};
    return mods_folder / from_utf8(".importing-" + id + "-" + std::to_string(process_id()) + "-" +
                                   std::to_string(counter.fetch_add(1u)));
}

// Where an update waits while its mod's folder is in use.
fs::path pending_folder(const fs::path& mods_folder, const std::string& id) {
    return mods_folder / from_utf8(".update-" + id);
}

// The start's check kept its report of each mod's files as they were (mod_log.cpp): gone with them, so the next import meets
// the files there are now. `id`: a mod's, or a pack's with its members ("<id>+").
void forget_checks(const fs::path& mods_folder, const std::string& id) {
    const fs::path kept = mods_folder / ".cooked" / "validate";
    std::error_code error;
    std::vector<fs::path> old;
    for (auto it = fs::directory_iterator(kept, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = utf8(it->path().filename());
        if (name == id + ".kept" || name == id + ".check" || name.starts_with(id + "+")) old.push_back(it->path());
    }
    for (const fs::path& file : old) fs::remove(file, error);
}

// Notes and pictures that may sit beside an archive's one top folder (it is still the mod's folder) or beside its .luma.
bool note_file(const fs::path& file) {
    const std::string extension = lower(utf8(file.extension()));
    for (const char* known : {".txt", ".md", ".markdown", ".pdf", ".url", ".htm", ".html", ".rtf", ".png", ".jpg", ".jpeg",
                              ".webp", ".gif", ".bmp", ".nfo"}) {
        if (extension == known) return true;
    }
    if (!extension.empty()) return false;
    const std::string name = lower(utf8(file.filename()));
    for (const char* known : {"license", "licence", "copying", "readme", "changelog", "changes", "credits", "authors", "notice"}) {
        if (name == known) return true;
    }
    return false;
}

// An archive's single top folder (with only notes beside it) becomes the mod's folder; twice at most. False: a file of it could not
// be moved, and the staging folder is no whole mod any more.
bool lift_top_folder(const fs::path& staging) {
    io::Patience patience;
    for (int pass = 0; pass < 2; ++pass) {
        std::error_code error;
        std::error_code walk_error;
        fs::path only;
        std::vector<fs::path> notes;
        bool lift = true;
        for (auto it = fs::directory_iterator(staging, walk_error); !walk_error && it != fs::directory_iterator();
             it.increment(walk_error)) {
            if (it->is_directory(error)) {
                if (!only.empty()) {
                    lift = false;
                    break;
                }
                only = it->path();
            } else if (note_file(it->path())) {
                notes.push_back(it->path());
            } else {
                lift = false;
                break;
            }
        }
        // An unread folder is not known to hold one folder only.
        if (walk_error || !lift || only.empty()) return true;
        // The folder's contents up; a note whose name the folder also has stays the folder's.
        const fs::path moved = staging / from_utf8(".lifting");
        io::move_path(only, moved, error, patience);
        if (error) return true;  // as it was unpacked
        walk_error.clear();
        for (auto it = fs::directory_iterator(moved, walk_error); !walk_error && it != fs::directory_iterator();
             it.increment(walk_error)) {
            const fs::path target = staging / it->path().filename();
            if (fs::exists(target, error)) fs::remove_all(target, error);
            io::move_path(it->path(), target, error, patience);
            if (error) return false;
        }
        if (walk_error) return false;
        fs::remove_all(moved, error);
    }
    return true;
}

// Programs and scripts: no mod has one, and an archive that brings one never puts it into the mods folder. `loose`: a mod
// that is no .luma, which has no libraries either (a .luma's own are the validator's to judge).
bool program_file(const fs::path& file, bool loose) {
    const std::string extension = lower(utf8(file.extension()));
    for (const char* known : {".exe", ".bat", ".cmd", ".com", ".ps1", ".psm1", ".scr", ".pif", ".msi", ".msix", ".appx", ".vbs", ".vbe",
                              ".wsf", ".hta", ".lnk", ".reg", ".jar", ".cpl", ".sh", ".command", ".app", ".apk"}) {
        if (extension == known) return true;
    }
    return loose && (extension == ".dll" || extension == ".so" || extension == ".dylib" || extension == ".sys");
}

// What an unpacked archive is (sites that take no .luma have it in a .zip, with a readme and pictures).
struct ArchiveShape {
    enum class Kind { Loose, Package, Folder, Refused } kind = Kind::Loose;
    fs::path at;                        // Package: the .luma. Folder: the folder with the mod's luma.json
    std::string why;                    // Refused: the message
    std::vector<fs::path> programs;     // Loose: what is left out
};

ArchiveShape shape_of(const fs::path& staging) {
    ArchiveShape shape;
    std::error_code error;
    std::vector<fs::path> files;
    std::vector<fs::path> packages;
    std::vector<fs::path> roots;  // folders with a luma.json, the outermost ones only
    bool pack = false;
    for (auto it = fs::recursive_directory_iterator(staging, error); !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code kind;
        if (!it->is_regular_file(kind)) continue;
        files.push_back(it->path());
        const std::string extension = lower(utf8(it->path().extension()));
        if (extension == ".luma") packages.push_back(it->path());
        pack = pack || extension == ".lumas";
        if (it->path().filename() == "luma.json") roots.push_back(it->path().parent_path());
    }
    const auto refuse = [&](std::string why, const std::vector<fs::path>& names) {
        for (std::size_t i = 0u; i < names.size() && i < 3u; ++i) why += (i == 0u ? ": " : ", ") + shown_name(utf8(names[i].filename()));
        shape.kind = ArchiveShape::Kind::Refused;
        shape.why = std::move(why);
        return shape;
    };
    if (error) return refuse("CANNOT MOVE THE MOD INTO PLACE", {});
    const auto inside = [](const fs::path& path, const fs::path& folder) {
        return std::mismatch(folder.begin(), folder.end(), path.begin(), path.end()).first == folder.end();
    };
    std::erase_if(roots, [&](const fs::path& root) {
        return std::any_of(roots.begin(), roots.end(), [&](const fs::path& other) { return other != root && inside(root, other); });
    });
    if (!roots.empty()) std::erase_if(packages, [&](const fs::path& file) { return inside(file, roots.front()); });
    if (roots.empty() && packages.empty()) {
        if (pack) return refuse("THIS ARCHIVE HOLDS A MODPACK. UNPACK IT AND IMPORT THE .LUMAS FILE", {});
        bool more = false;
        for (const fs::path& file : files) {
            if (program_file(file, true)) {
                shape.programs.push_back(file);
            } else {
                // Pictures may be a texture pack; a readme alone is none.
                const std::string extension = lower(utf8(file.extension()));
                more = more || !note_file(file) || extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".webp";
            }
        }
        return more ? shape : refuse("THIS ARCHIVE HOLDS NO MOD", {});
    }
    if (roots.size() + packages.size() > 1u || pack) {
        std::vector<fs::path> names = packages;
        names.insert(names.end(), roots.begin(), roots.end());
        return refuse("THIS ARCHIVE HOLDS MORE THAN ONE MOD", names);
    }
    shape.at = roots.empty() ? packages.front() : roots.front();
    std::vector<fs::path> junk;
    for (const fs::path& file : files) {
        const bool own = roots.empty() ? file == shape.at : inside(file, shape.at);
        if (own ? !roots.empty() && program_file(file, false) : !note_file(file)) junk.push_back(file);
    }
    if (!junk.empty()) return refuse("THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD", junk);
    shape.kind = roots.empty() ? ArchiveShape::Kind::Package : ArchiveShape::Kind::Folder;
    return shape;
}

std::string relative_key(const fs::path& file, const fs::path& root) {
    return galaxy::generic_path_text(file.lexically_relative(root));
}

// Every file of a mod folder by its path inside it, with its size; clutter left out.
std::map<std::string, std::uint64_t> file_sizes(const fs::path& root) {
    std::map<std::string, std::uint64_t> out;
    std::error_code error;
    fs::recursive_directory_iterator it(root, error);
    for (const fs::recursive_directory_iterator end{}; !error && it != end; it.increment(error)) {
        if (system_clutter(utf8(it->path().filename()))) {
            if (it->is_directory(error)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(error)) out[relative_key(it->path(), root)] = it->file_size(error);
    }
    return out;
}

bool same_bytes(const fs::path& a, const fs::path& b, std::vector<char>& one, std::vector<char>& two) {
    std::ifstream first(a, std::ios::binary);
    std::ifstream second(b, std::ios::binary);
    if (!first || !second) return false;
    while (first && second) {
        first.read(one.data(), static_cast<std::streamsize>(one.size()));
        second.read(two.data(), static_cast<std::streamsize>(two.size()));
        if (first.gcount() != second.gcount() ||
            std::memcmp(one.data(), two.data(), static_cast<std::size_t>(first.gcount())) != 0) {
            return false;
        }
    }
    return first.eof() && second.eof();
}

// Whether the mod folder `other` holds exactly the files staged (same paths, sizes and bytes; clutter aside). Most
// folders differ at their first file, so a mods folder of large packs is not read through.
bool same_mod(const fs::path& staging, const std::map<std::string, std::uint64_t>& files, const fs::path& other,
              std::vector<char>& one, std::vector<char>& two) {
    std::error_code error;
    std::size_t seen = 0;
    fs::recursive_directory_iterator it(other, error);
    for (const fs::recursive_directory_iterator end{}; !error && it != end; it.increment(error)) {
        if (system_clutter(utf8(it->path().filename()))) {
            if (it->is_directory(error)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory(error)) continue;
        if (!it->is_regular_file(error)) return false;
        const auto found = files.find(relative_key(it->path(), other));
        if (found == files.end() || found->second != it->file_size(error)) return false;
        ++seen;
    }
    if (error || seen != files.size()) return false;
    for (const auto& [name, size] : files) {
        if (size != 0u && !same_bytes(staging / from_utf8(name), other / from_utf8(name), one, two)) return false;
    }
    return true;
}

// The mod already in `mods_folder` with exactly the staged files (`id`'s own folder first), or empty.
std::string identical_mod(const fs::path& staging, const fs::path& mods_folder, const std::string& id) {
    const std::map<std::string, std::uint64_t> files = file_sizes(staging);
    if (files.empty()) return {};
    std::vector<char> one(std::size_t{1} << 20u);
    std::vector<char> two(one.size());
    std::error_code error;
    if (fs::is_directory(mods_folder / from_utf8(id), error) && same_mod(staging, files, mods_folder / from_utf8(id), one, two)) {
        return id;
    }
    std::error_code walk_error;
    for (auto it = fs::directory_iterator(mods_folder, walk_error); !walk_error && it != fs::directory_iterator();
         it.increment(walk_error)) {
        const std::string name = utf8(it->path().filename());
        if (name.empty() || name.front() == '.' || name == id || !it->is_directory(error)) continue;
        if (same_mod(staging, files, it->path(), one, two)) return name;
    }
    return {};
}

// Its name and what it holds, as the MODS page lists them.
void describe(ImportResult& result) {
    result.title = result.id;
    for (const ModInfo& mod : scan_mods()) {
        if (mod.id != result.id) continue;
        if (!mod.pack_title.empty()) result.title = mod.pack_title;
        result.kinds = change_kinds(mod);
        // As the menu translates it: the words before ": ", the name, then the line of its own.
        if (!mod.problem.empty() && !result.already) result.message = "IMPORTED: " + result.title + ". " + mod.problem;
    }
}

struct Writer {
    fs::path staging;
    const std::function<void(const ImportProgress&)>* progress = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    ImportProgress state;
    std::chrono::steady_clock::time_point last_report{};

    void report(bool force = false) {
        if (progress == nullptr || !*progress) return;
        const auto now = std::chrono::steady_clock::now();
        if (!force && now - last_report < std::chrono::milliseconds(100)) return;
        last_report = now;
        (*progress)(state);
    }
    [[nodiscard]] bool cancelled() const { return cancel != nullptr && cancel->load(std::memory_order_relaxed); }
};

struct ArchiveClose {
    void operator()(archive* a) const { archive_read_free(a); }
};
using ArchiveReader = std::unique_ptr<archive, ArchiveClose>;

// A reader on a file from a stranger: the formats the manual names, zip, 7z and rar (mod_archive_formats.h, D-33), and no
// other format or filter: for one it was built without (bzip2, zstd, lz4, lzop, lrzip, grzip) libarchive starts a program of that
// name, found beside the game, in the current folder or on PATH, on the file's bytes (D-34). A call that does not answer ARCHIVE_OK is
// one that would (ARCHIVE_WARN, "using external program"): nothing is opened then. Null when the file does not open; `error` gets
// libarchive's words.
ArchiveReader open_archive(const fs::path& source, std::size_t block, std::string* error = nullptr) {
    ArchiveReader reader(archive_read_new());
    if (reader == nullptr) return nullptr;
    archive* const a = reader.get();
    char start[8]{};
    std::ifstream in(source, std::ios::binary);
    in.read(start, sizeof(start));
    const std::string_view named(start, static_cast<std::size_t>(in.gcount()));
    in.close();
    bool ok = read_mod_archive_formats(a, named);
#if defined(_WIN32)
    ok = ok && archive_read_open_filename_w(a, source.c_str(), block) == ARCHIVE_OK;
#else
    ok = ok && archive_read_open_filename(a, source.c_str(), block) == ARCHIVE_OK;
#endif
    if (ok) return reader;
    if (error != nullptr && archive_error_string(a) != nullptr) *error = archive_error_string(a);
    return nullptr;
}

// One archive into `writer.staging`; false with `message` on a failure. An entry whose name would leave the folder, names a
// device or is a link is never written; it is counted in result.skipped.
bool extract_archive(const fs::path& source, Writer& writer, ImportResult& result) {
    std::string refused;
    const ArchiveReader opened = open_archive(source, 1u << 20, &refused);
    if (opened == nullptr) {
        result.message = "CANNOT OPEN THE ARCHIVE: " + refused;
        return false;
    }
    archive* const reader = opened.get();
    std::error_code error;
    writer.state.total = fs::file_size(source, error);
    const std::uint64_t room = import_room(writer.staging);
    std::vector<char> buffer(1u << 20);
    archive_entry* entry = nullptr;
    std::uint64_t entries = 0;
    // The files written, by their path in the archive: one the disk already holds in the fresh staging folder is a
    // name it folds into another (a case clash) or a name given twice, which would leave the validator one of them.
    std::set<std::string> written;
    for (;;) {
        const int next = archive_read_next_header(reader, &entry);
        if (next == ARCHIVE_EOF) break;
        if (next == ARCHIVE_FATAL || next == ARCHIVE_FAILED) {
            result.message = "THIS DOWNLOAD IS DAMAGED. DOWNLOAD IT AGAIN";
            return false;
        }
        if (++entries > kImportEntryLimit) {
            result.message = "THE ARCHIVE HOLDS TOO MANY FILES";
            return false;
        }
        if (writer.cancelled()) {
            result.message = "CANCELLED";
            return false;
        }
        if (archive_entry_is_encrypted(entry)) {
            result.message = "THIS ARCHIVE HAS A PASSWORD. UNPACK IT FIRST, THEN ADD THE FOLDER";
            return false;
        }
        std::string name;
#if defined(_WIN32)
        if (const wchar_t* wide = archive_entry_pathname_w(entry)) {
            name = utf8(fs::path(wide));
        } else if (const char* narrow = archive_entry_pathname(entry)) {
            name = narrow;
        }
#else
        if (const char* text = archive_entry_pathname_utf8(entry)) {
            name = text;
        } else if (const char* narrow = archive_entry_pathname(entry)) {
            name = narrow;
        }
#endif
        bool harmless = false;
        const fs::path relative = safe_relative(name, &harmless);
        const auto type = archive_entry_filetype(entry);
        if (harmless) continue;  // clutter, or the archive's own top folder
        if (relative.empty() || archive_entry_hardlink(entry) != nullptr || type == AE_IFLNK ||
            (type != AE_IFREG && type != AE_IFDIR)) {
            if (result.skipped_names.size() < kSkippedNamed) result.skipped_names.push_back(shown_name(name));
            ++result.skipped;
            continue;
        }
        const fs::path target = writer.staging / relative;
        if (type == AE_IFDIR) {
            fs::create_directories(target, error);
            continue;
        }
        fs::create_directories(target.parent_path(), error);
        std::error_code exists_error;
        if (!written.insert(utf8(relative)).second || fs::exists(target, exists_error)) {
            result.message = "TWO FILES IN THE ARCHIVE HAVE THE SAME NAME ON THIS SYSTEM: " + utf8(relative);
            return false;
        }
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (!out) {
            result.message = "CANNOT WRITE: " + utf8(relative.filename()) + ". IS THE DISK FULL?";
            return false;
        }
        writer.state.current = utf8(relative);
        std::uint64_t wrote = 0;
        for (;;) {
            const la_ssize_t read = archive_read_data(reader, buffer.data(), buffer.size());
            if (read == 0) break;
            if (read < 0) {
                const char* why = archive_error_string(reader);
                result.message = "CANNOT READ: " + utf8(relative.filename()) + (why != nullptr && why[0] != '\0' ? " (" + std::string(why) + ")" : std::string());
                return false;
            }
            out.write(buffer.data(), read);
            if (!out) {
                result.message = "CANNOT WRITE: " + utf8(relative.filename()) + ". IS THE DISK FULL?";
                return false;
            }
            wrote += static_cast<std::uint64_t>(read);
            result.bytes += static_cast<std::uint64_t>(read);
            const auto packed = static_cast<std::uint64_t>(std::max<la_int64_t>(archive_filter_bytes(reader, -1), 0));
            if (result.bytes > kImportByteLimit || (result.bytes > kRatioFree && result.bytes / kRatioMost > packed)) {
                result.message = "THE ARCHIVE UNPACKS TO TOO MUCH DATA";
                return false;
            }
            if (result.bytes > room) {
                result.message = "THERE IS NOT ENOUGH FREE SPACE FOR THIS MOD";
                return false;
            }
            writer.state.done = packed;
            writer.report();
            if (writer.cancelled()) {
                result.message = "CANCELLED";
                return false;
            }
        }
        if (!whole_after_close(out, target, wrote)) {
            result.message = "CANNOT WRITE: " + utf8(relative.filename()) + ". IS THE DISK FULL?";
            return false;
        }
        ++result.files;
    }
    return true;
}

// The import of a package that holds entries no mod may have: refused, with each of them as a finding when the check did
// not say it itself (`why` in the rules' words, L102 and L104).
void refuse_skipped(ImportResult& result, const std::string& file) {
    result.ok = false;
    result.refused = true;
    if (!result.findings.empty() && std::any_of(result.findings.begin(), result.findings.end(), [](const ImportResult::Finding& f) { return f.error; })) return;
    for (const std::string& name : result.skipped_names) {
        result.findings.push_back({true, 102u, file, file + " holds " + name + ", a name or a kind no mod may have.", 0u, 0u});
    }
}

bool copy_folder(const fs::path& source, Writer& writer, ImportResult& result) {
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(source, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        // The same files as the copy below. A size that cannot be read counts nothing: file_size() then gives the largest number there is.
        if (system_clutter(utf8(it->path().filename()))) {
            if (it->is_directory(error)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink(error) || !it->is_regular_file(error)) continue;
        std::error_code unread;
        const std::uintmax_t size = detail::g_import_file_size != nullptr ? detail::g_import_file_size(it->path(), unread) : it->file_size(unread);
        if (!unread) writer.state.total += size;
    }
    error.clear();
    if (writer.state.total > import_room(writer.staging)) {
        result.message = "THERE IS NOT ENOUGH FREE SPACE FOR THIS MOD";
        return false;
    }
    for (auto it = fs::recursive_directory_iterator(source, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (system_clutter(utf8(it->path().filename()))) {
            if (it->is_directory(error)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink(error)) continue;
        const fs::path relative = fs::relative(it->path(), source, error);
        const fs::path target = writer.staging / relative;
        if (it->is_directory(error)) {
            fs::create_directories(target, error);
            continue;
        }
        if (!it->is_regular_file(error)) continue;
        fs::create_directories(target.parent_path(), error);
        writer.state.current = utf8(relative);
        std::error_code copy_error;
        fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, copy_error);
        if (copy_error) {
            result.message = "CANNOT COPY: " + utf8(relative.filename()) + " (" + copy_error.message() + ")";
            return false;
        }
        const std::uint64_t size = it->file_size(error);
        if (detail::g_import_file_closed != nullptr) detail::g_import_file_closed(target);
        if (const std::uintmax_t copied = fs::file_size(target, copy_error); copy_error || copied != size) {
            result.message = "CANNOT WRITE: " + utf8(relative.filename()) + ". IS THE DISK FULL?";
            return false;
        }
        result.bytes += size;
        ++result.files;
        writer.state.done += size;
        writer.report();
        if (writer.cancelled()) {
            result.message = "CANCELLED";
            return false;
        }
    }
    if (error) {
        result.message = "CANNOT READ THE FOLDER: " + error.message();
        return false;
    }
    return true;
}

// Nebula's own video player reads the Switch version's cutscenes (VP9) through Windows' decoders; on the other systems a
// movie is a .nmov (movie_playback.h), which LumaLink makes from them.
#if defined(_WIN32)
constexpr bool kPlaysSwitchMovies = true;
#else
constexpr bool kPlaysSwitchMovies = false;
#endif

// The Switch version's files as a mod's textures/ and movies/ in the staging folder.
bool convert_switch(const SwitchConverter& converter, const fs::path& source, Writer& writer, ImportResult& result) {
    NebulaSwitchReport report{};
    report.size = sizeof(report);
    char why[512]{};
    const auto tell = [](void* context, std::uint64_t done, std::uint64_t total) -> std::int32_t {
        Writer& to = *static_cast<Writer*>(context);
        to.state.done = done;
        to.state.total = total;
        to.report();
        return to.cancelled() ? 0 : 1;
    };
    const bool made = converter.convert(utf8(source).c_str(), utf8(writer.staging).c_str(), kPlaysSwitchMovies ? 1 : 0,
                                        import_room(writer.staging), tell, &writer, &report, why, sizeof(why)) != 0;
    if (!made) {
        const std::string_view said = why;
        result.message = said == "CANCELLED" ? "CANCELLED"
                         : std::strcmp(why, "NO ROOM") == 0 ? "THERE IS NOT ENOUGH FREE SPACE FOR THIS MOD"
                                             : "CANNOT READ THE FOLDER: " + std::string(said);
        return false;
    }
    if (report.matched == 0u && report.movies_written == 0u) {
        result.message = "THE FOLDER HOLDS NO FILES";
        return false;
    }
    result.files = report.files;
    result.bytes = report.bytes;
    result.switch_pictures = report.pictures;
    result.switch_matched = report.matched;
    result.switch_movies = report.movies;
    result.switch_movies_in = report.movies_written;
    constexpr std::string_view manifest =
        "{\n  \"name\": \"Switch HD\",\n  \"description\": \"HD textures and cutscenes from your own copy of the Switch version. "
        "This mod is only for you, so please don't share it.\"\n}\n";
    if (!io::write_file_atomically(writer.staging / "manifest.json", manifest)) {
        result.message = "CANNOT WRITE: manifest.json. IS THE DISK FULL?";
        return false;
    }
    return true;
}

}  // namespace

bool is_pack_file(const fs::path& path) {
    return lower(utf8(path.extension())) == ".lumas";
}

fs::path packs_folder(const fs::path& mods_folder) {
    return mods_folder / "packs";
}

ImportResult import_pack(const fs::path& source, const fs::path& mods_folder, const PackCheck& check,
                         const std::function<void(const ImportProgress&)>& progress, const std::atomic<bool>* cancel) {
    ImportResult result;
    std::error_code error;
    if (!fs::is_regular_file(source, error)) {
        result.message = "NOT FOUND: " + utf8(source.filename());
        return result;
    }
    if (!check) {
        // A pack's members are trusted by their SHA-256 and their own checks: none placed unchecked (M-144).
        result.refused = true;
        result.message = "THE MOD CHECKER DID NOT LOAD: REINSTALL NEBULA";
        return result;
    }
    PackFacts facts;
    if (!check(source, facts, result) || result.refused || !galaxy::luma::valid_mod_id(facts.id)) {
        result.ok = false;
        result.refused = true;
        result.title = facts.name.empty() ? (facts.id.empty() ? utf8(source.stem()) : facts.id) : facts.name;
        result.message = "NOT IMPORTED: " + result.title;  // the result page lists the findings under it
        return result;
    }
    result.id = facts.id;
    result.title = facts.name.empty() ? facts.id : facts.name;
    result.new_version = facts.version;
    const fs::path packs = packs_folder(mods_folder);
    fs::create_directories(packs, error);
    Writer writer;
    writer.staging = staging_folder(packs, facts.id);
    writer.progress = &progress;
    writer.cancel = cancel;
    fs::create_directories(writer.staging, error);
    if (error) {
        result.message = "CANNOT WRITE TO THE MODS FOLDER: " + error.message();
        return result;
    }
    const auto fail = [&](std::string message) {
        std::error_code ignored;
        fs::remove_all(writer.staging, ignored);
        result.ok = false;
        result.message = std::move(message);
        return result;
    };
    if (!extract_archive(source, writer, result)) return fail(result.message);
    if (result.skipped != 0u) {
        refuse_skipped(result, utf8(source.filename()));
        return fail("NOT IMPORTED: " + result.title);
    }
    // Each bundled member unpacked for the game (members/<id>), from its .luma as shipped; external members are the
    // player's to fetch and are not placed.
    for (const PackFacts::Member& member : facts.members) {
        if (member.file.empty()) continue;
        if (!galaxy::luma::valid_mod_id(member.id)) return fail("THIS DOWNLOAD IS DAMAGED. DOWNLOAD IT AGAIN");
        Writer unpack;
        unpack.staging = writer.staging / "members" / from_utf8(member.id);
        unpack.cancel = cancel;
        fs::create_directories(unpack.staging, error);
        ImportResult inner;
        if (!extract_archive(writer.staging / safe_relative(member.file), unpack, inner)) return fail(inner.message);
        if (inner.skipped != 0u) {
            refuse_skipped(inner, member.file);
            result.refused = true;
            result.findings = std::move(inner.findings);
            return fail("NOT IMPORTED: " + result.title);
        }
        if (!lift_top_folder(unpack.staging)) return fail("CANNOT MOVE THE MOD INTO PLACE");
        const std::optional<galaxy::luma::Manifest> manifest = galaxy::luma::read_manifest(unpack.staging);
        if (!manifest || manifest->id != member.id) return fail("THIS DOWNLOAD IS DAMAGED. DOWNLOAD IT AGAIN");
    }
    if (!on_the_disk(writer.staging)) return fail(kDiskRefused);
    const fs::path final_folder = packs / from_utf8(facts.id);
    if (fs::exists(final_folder, error)) {
        const auto read = [](const fs::path& file) {
            std::ifstream in(file, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        const std::string installed = read(final_folder / "pack.json");
        if (!installed.empty() && installed == read(writer.staging / "pack.json")) {
            // The same pack.json names every member by its SHA-256: the same pack, nothing to replace.
            fs::remove_all(writer.staging, error);
            result.already = true;
            result.ok = true;
            result.message = "ALREADY IN YOUR MODS: " + result.title;
            return result;
        }
        result.replaced = true;
        const std::vector<std::string> active = session_mods().active;
        const std::string prefix = facts.id + "+";
        const bool in_play = std::any_of(active.begin(), active.end(), [&](const std::string& id) { return id.starts_with(prefix); });
        fs::path previous;
        if (!in_play) {
            previous = staging_folder(packs, facts.id + "-previous");
            io::Patience soon{std::chrono::milliseconds(500)};  // in use for longer: the update waits for the next start
            io::move_path(final_folder, previous, error, soon);
        }
        if (in_play || error) {
            const fs::path waiting = pending_folder(packs, facts.id);
            std::error_code pending_error;
            fs::remove_all(waiting, pending_error);
            io::move_path(writer.staging, waiting, pending_error);
            if (pending_error) return fail("IN USE: " + facts.id + ". CLOSE ANY PROGRAM USING ITS FILES AND TRY AGAIN");
            result.pending = true;
        } else {
            io::move_path(writer.staging, final_folder, error);
            if (error) {
                io::move_path(previous, final_folder, error);
                return fail("CANNOT MOVE THE MOD INTO PLACE");
            }
            fs::remove_all(previous, error);
        }
    } else {
        io::move_path(writer.staging, final_folder, error);
        if (error) return fail("CANNOT MOVE THE MOD INTO PLACE");
    }
    names_on_the_disk(packs);
    forget_checks(mods_folder, facts.id);
    if (!result.pending) fs::remove_all(pending_folder(packs, facts.id), error);
    writer.state.done = writer.state.total;
    writer.report(true);
    result.ok = true;
    // As the menu translates it: the words before ": ", the name.
    result.message = (result.replaced ? "UPDATED: " : "IMPORTED: ") + result.title;
    return result;
}

fs::path import_staging_folder(const fs::path& mods_folder, const std::string& name) {
    return staging_folder(mods_folder, folder_name(name));
}

bool is_mod_archive(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) return false;
    const ArchiveReader reader = open_archive(path, 1u << 16);
    archive_entry* entry = nullptr;
    // An archive gives a header of one of the formats open_archive reads; a plain file gives none.
    return reader != nullptr && archive_read_next_header(reader.get(), &entry) == ARCHIVE_OK;
}

ImportResult import_mod(const fs::path& source, const fs::path& mods_folder,
                        const std::function<void(const ImportProgress&)>& progress, const std::atomic<bool>* cancel,
                        const ImportCheck& check, bool allow_older) {
    ImportResult result;
    std::error_code error;
    const bool folder = fs::is_directory(source, error);
    if (!folder && !fs::is_regular_file(source, error)) {
        result.message = "NOT FOUND: " + utf8(source.filename());
        return result;
    }
    // A .luma is a package by its name (luma.md 2): one that is not a zip, or holds no luma.json, is refused as a broken
    // mod, never placed as files. The validator says why in its own words on the file the player gave (L100, L200).
    const bool luma_file = !folder && lower(utf8(source.extension())) == ".luma";
    const auto refuse_luma = [&]() {
        result.ok = false;
        result.id.clear();
        result.title = utf8(source.filename());
        result.findings.clear();
        if (!check || check(source, std::string(), result) || !result.refused) {
            result.refused = true;
            if (result.findings.empty()) {
                result.findings.push_back({true, 200u, result.title, result.title + " has no luma.json.", 0u, 0u});
            }
        }
        result.message = "NOT IMPORTED: " + result.title;
        return result;
    };
    if (luma_file && !is_mod_archive(source)) {
        return refuse_luma();
    }
    if (!folder && !is_mod_archive(source)) {
        result.message = "NOT AN ARCHIVE NEBULA READS (ZIP, 7Z OR RAR): " + utf8(source.filename());
        return result;
    }
    if (folder) {
        // A mod folder inside the mods folder (or the mods folder itself) is already there.
        const fs::path canonical_source = fs::weakly_canonical(source, error);
        const fs::path canonical_mods = fs::weakly_canonical(mods_folder, error);
        if (canonical_source == canonical_mods || canonical_source.parent_path() == canonical_mods) {
            result.message = "THIS FOLDER IS ALREADY IN THE MODS FOLDER";
            return result;
        }
        // One that holds the mods folder would be copied into itself.
        if (std::mismatch(canonical_source.begin(), canonical_source.end(), canonical_mods.begin(), canonical_mods.end()).first ==
            canonical_source.end()) {
            result.message = "THIS FOLDER HOLDS THE MODS FOLDER";
            return result;
        }
    }
    const SwitchConverter converter = folder && g_switch_converter != nullptr ? g_switch_converter() : SwitchConverter{};
    const bool from_switch = converter.find != nullptr && converter.convert != nullptr && converter.find(utf8(source).c_str()) != 0;
    fs::create_directories(mods_folder, error);
    result.id = from_switch ? std::string(kSwitchModId) : folder_name(utf8(folder ? source.filename() : source.stem()));
    // A .luma is checked as the player gave it, before anything of it is unpacked: the rules on its names, links, sizes and
    // checksums are about the zip, which the folder it unpacks to no longer shows (M-7).
    if (luma_file && check) {
        const ImportPeek there = peek_import(source, mods_folder);
        // As the folder it would be placed in: the one it replaces, else its own id.
        const std::string& as = !there.folder.empty() ? there.folder : !there.id.empty() ? there.id : result.id;
        if (!check(source, std::string(as), result) && result.refused) {
            result.ok = false;
            result.id.clear();
            result.title = there.name.empty() ? utf8(source.filename()) : there.name;
            result.message = "NOT IMPORTED: " + result.title;  // the result page lists the findings under it
            return result;
        }
    }
    Writer writer;
    writer.staging = staging_folder(mods_folder, result.id);
    writer.progress = &progress;
    writer.cancel = cancel;
    fs::create_directories(writer.staging, error);
    if (error) {
        result.message = "CANNOT WRITE TO THE MODS FOLDER: " + error.message();
        return result;
    }
    const bool copied = from_switch ? convert_switch(converter, source, writer, result)
                        : folder    ? copy_folder(source, writer, result)
                                    : extract_archive(source, writer, result);
    if (luma_file && copied && (result.files == 0u || !fs::is_regular_file(writer.staging / "luma.json", error))) {
        // Its luma.json at the top (a .luma has no folder above it to lift).
        fs::remove_all(writer.staging, error);
        return refuse_luma();
    }
    if (!copied || result.files == 0u) {
        if (copied) result.message = folder ? "THE FOLDER HOLDS NO FILES" : "THE ARCHIVE HOLDS NO FILES";
        fs::remove_all(writer.staging, error);
        result.ok = false;
        return result;
    }
    if (!folder && !luma_file) {
        const auto refuse = [&](std::string why) {
            fs::remove_all(writer.staging, error);
            result.ok = false;
            result.id.clear();
            result.title = utf8(source.filename());
            result.message = std::move(why);
            return result;
        };
        const ArchiveShape shape = shape_of(writer.staging);
        if (shape.kind == ArchiveShape::Kind::Refused) {
            result.refused = true;
            return refuse(shape.why);
        }
        if (shape.kind != ArchiveShape::Kind::Loose && result.skipped != 0u) {
            // A package is placed whole or not at all.
            refuse_skipped(result, utf8(source.filename()));
            return refuse("NOT IMPORTED: " + utf8(source.filename()));
        }
        if (shape.kind == ArchiveShape::Kind::Package) {
            // As if the .luma had been given alone; what lies beside it is not the mod's.
            ImportResult of_package = import_mod(shape.at, mods_folder, progress, cancel, check, allow_older);
            fs::remove_all(writer.staging, error);
            return of_package;
        }
        if (shape.kind == ArchiveShape::Kind::Folder) {
            if (shape.at != writer.staging) {
                // The mod's folder alone, without the folders and notes around it.
                const fs::path mod = staging_folder(mods_folder, result.id);
                io::Patience patience;
                io::move_path(shape.at, mod, error, patience);
                if (error) return refuse("CANNOT MOVE THE MOD INTO PLACE");
                fs::remove_all(writer.staging, error);
                writer.staging = mod;
            }
        } else {
            for (const fs::path& program : shape.programs) {
                fs::remove(program, error);
                if (error) return refuse("CANNOT MOVE THE MOD INTO PLACE");
                if (result.program_names.size() < kSkippedNamed) result.program_names.push_back(shown_name(utf8(program.filename())));
                ++result.programs;
            }
            if (!lift_top_folder(writer.staging)) return refuse("CANNOT MOVE THE MOD INTO PLACE");
        }
    }
    if (result.skipped != 0u && (luma_file || fs::is_regular_file(writer.staging / "luma.json", error))) {
        // A package is placed whole or not at all.
        refuse_skipped(result, utf8(source.filename()));
        fs::remove_all(writer.staging, error);
        result.id.clear();
        result.title = utf8(source.filename());
        result.message = "NOT IMPORTED: " + result.title;
        return result;
    }
    // A Riivolution, files or loose mod where only converted mods play (M-105): never placed to show a problem later.
    if (!plays_unconverted_mods() && unconverted_mod(writer.staging)) {
        fs::remove_all(writer.staging, error);
        result.title = result.id;
        result.message = "NOT IMPORTED: " + result.id + ". CONVERT THIS MOD WITH LUMALINK ON A COMPUTER, THEN OPEN THE FILE HERE";
        return result;
    }
    const std::optional<galaxy::luma::Manifest> manifest = galaxy::luma::read_manifest(writer.staging);
    if (manifest && !manifest->id.empty()) {
        // A .luma is its id: the folder holding that id is the one updated, whatever its name (copied in by hand, or
        // renamed). A folder of its name holding another mod is left alone: this one takes a name of its own.
        result.new_version = manifest->version;
        const auto id_in = [&](const fs::path& folder) {
            const std::optional<galaxy::luma::Manifest> there = galaxy::luma::read_manifest(folder);
            return there && there->id == manifest->id ? std::optional<std::string>(there->version) : std::nullopt;
        };
        result.id = folder_name(manifest->id);
        std::error_code walk_error;
        std::optional<std::string> found;
        if (fs::is_directory(mods_folder / from_utf8(result.id), error)) found = id_in(mods_folder / from_utf8(result.id));
        for (auto it = fs::directory_iterator(mods_folder, walk_error); !found && !walk_error && it != fs::directory_iterator();
             it.increment(walk_error)) {
            const std::string name = utf8(it->path().filename());
            if (name.empty() || name.front() == '.' || !it->is_directory(error)) continue;
            if ((found = id_in(it->path()))) result.id = name;
        }
        if (found) {
            result.old_version = *found;
        } else {
            for (unsigned n = 2u; fs::exists(mods_folder / from_utf8(result.id), error); ++n) {
                result.id = folder_name(manifest->id) + "-" + std::to_string(n);
            }
        }
    }
    // A Dolphin texture pack takes the game's texture names here, once (dolphin_pack.h); compared and kept converted.
    if (galaxy::textures::has_dolphin_files(writer.staging) && galaxy::textures::wait_for_index()) {
        const galaxy::textures::DolphinConversion converted =
            galaxy::textures::convert_dolphin_pack(writer.staging, galaxy::textures::names());
        result.dolphin_files = converted.files;
        result.dolphin_textures = converted.textures;
        result.dolphin_unmatched = converted.unmatched.size();
    }
    // The same pack again (under any file name, as a browser's "(1)" copy, or the folder it came from): nothing is
    // added or replaced, and the player is told where it is.
    if (const std::string same = identical_mod(writer.staging, mods_folder, result.id); !same.empty()) {
        fs::remove_all(writer.staging, error);
        // The version that waits for the next start is not the one the player wants: the last import decides.
        fs::remove_all(pending_folder(mods_folder, same), error);
        result.id = same;
        result.already = true;
        result.ok = true;
        describe(result);
        result.message = "ALREADY IN YOUR MODS: " + result.title;
        return result;
    }
    // An older version of the installed mod replaces it only when the player said so (M-106): asked first, nothing added.
    if (manifest && !allow_older && !result.old_version.empty() && !result.new_version.empty() &&
        galaxy::luma::compare_versions(result.new_version, result.old_version) < 0) {
        fs::remove_all(writer.staging, error);
        result.older = true;
        result.title = manifest->name.fallback.empty() ? manifest->id : manifest->name.fallback;
        result.message = "OLDER VERSION: " + result.title + " (" + result.old_version + " TO " + result.new_version + ")";
        return result;
    }
    // A package passes the check before anything is placed (validator.md 2 "at import"): refused, nothing is added. A .luma
    // passed as a file already; the folder is what will be played, so it is checked as well, and its findings are the ones
    // shown (the file's own notes before them).
    std::vector<ImportResult::Finding> of_the_file;
    of_the_file.swap(result.findings);
    std::erase_if(of_the_file, [](const ImportResult::Finding& f) { return f.code < 100u || f.code > 108u; });
    const bool passed = !manifest || !check || check(writer.staging, result.id, result) || !result.refused;
    result.findings.insert(result.findings.begin(), std::make_move_iterator(of_the_file.begin()), std::make_move_iterator(of_the_file.end()));
    if (!passed) {
        fs::remove_all(writer.staging, error);
        result.ok = false;
        const std::string name = manifest->name.fallback.empty() ? manifest->id : manifest->name.fallback;
        result.title = name;
        result.message = "NOT IMPORTED: " + name;  // the result page lists the findings under it
        return result;
    }
    if (!on_the_disk(writer.staging)) {
        fs::remove_all(writer.staging, error);
        result.message = kDiskRefused;
        return result;
    }
    // In place: an existing mod of that name is replaced (its settings, kept by name, stay).
    const fs::path final_folder = mods_folder / from_utf8(result.id);
    fs::path previous;
    if (fs::exists(final_folder, error)) {
        // A mod this run plays keeps its folder until the next start on every system (M-107): its files are read while
        // the game plays, against the plan made from them at the start. Elsewhere the move aside fails only on Windows,
        // where a program holds a file of it open.
        const std::vector<std::string> active = session_mods().active;
        const bool in_play = std::find(active.begin(), active.end(), result.id) != active.end();
        if (!in_play) {
            previous = staging_folder(mods_folder, result.id + "-previous");
            io::Patience soon{std::chrono::milliseconds(500)};  // in use for longer: the update waits for the next start
            io::move_path(final_folder, previous, error, soon);
        }
        if (in_play || error) {
            // In use (Windows: a program has a file of it open): the update waits beside it for the next start.
            const fs::path waiting = pending_folder(mods_folder, result.id);
            std::error_code pending_error;
            fs::remove_all(waiting, pending_error);
            io::move_path(writer.staging, waiting, pending_error);
            if (pending_error) {
                fs::remove_all(writer.staging, error);
                result.message = "IN USE: " + result.id + ". CLOSE ANY PROGRAM USING ITS FILES AND TRY AGAIN";
                return result;
            }
            previous.clear();
            error.clear();
            result.pending = true;
        }
        result.replaced = true;
    }
    if (!result.pending) io::move_path(writer.staging, final_folder, error);
    if (error) {
        if (!previous.empty()) io::move_path(previous, final_folder, error);
        fs::remove_all(writer.staging, error);
        result.message = "CANNOT MOVE THE MOD INTO PLACE";
        result.replaced = false;
        return result;
    }
    names_on_the_disk(mods_folder);
    forget_checks(mods_folder, result.id);
    if (!previous.empty()) fs::remove_all(previous, error);
    // An update that waited from before is older than this one.
    if (!result.pending) fs::remove_all(pending_folder(mods_folder, result.id), error);
    writer.state.done = writer.state.total;
    writer.report(true);
    describe(result);
    result.ok = true;
    if (result.message.empty()) {
        const std::string name = result.title.empty() ? result.id : result.title;
        if (result.replaced && !result.old_version.empty() && !result.new_version.empty()) {
            const int order = galaxy::luma::compare_versions(result.new_version, result.old_version);
            // As the menu translates it: the words before ": ", the name, the versions in brackets.
            result.message = order > 0   ? "UPDATED: " + name + " (" + result.old_version + " TO " + result.new_version + ")"
                             : order < 0 ? "OLDER VERSION: " + name + " (" + result.old_version + " TO " + result.new_version + ")"
                                         : "REPLACED: " + name + " (" + result.new_version + ")";
        } else {
            result.message = (result.replaced ? "UPDATED: " : "IMPORTED: ") + name +
                             (result.kinds.empty() ? std::string() : " (" + result.kinds + ")");
        }
    }
    return result;
}

ImportPeek peek_import(const fs::path& source, const fs::path& mods_folder) {
    ImportPeek peek;
    std::error_code error;
    std::optional<galaxy::luma::Manifest> manifest;
    if (fs::is_directory(source, error)) {
        manifest = galaxy::luma::read_manifest(source);
    } else {
        const ArchiveReader opened = open_archive(source, 1u << 16);
        if (opened == nullptr) return peek;
        archive* const reader = opened.get();
        archive_entry* entry = nullptr;
        for (std::uint64_t entries = 0; entries < kImportEntryLimit && archive_read_next_header(reader, &entry) == ARCHIVE_OK;
             ++entries) {
            const char* const raw = archive_entry_pathname_utf8(entry);
            std::string name = raw != nullptr ? raw : (archive_entry_pathname(entry) ? archive_entry_pathname(entry) : "");
            std::replace(name.begin(), name.end(), '\\', '/');
            if (name.starts_with("./")) name.erase(0, 2u);
            const std::size_t slash = name.find('/');
            const bool top = name == "luma.json" ||
                             (slash != std::string::npos && name.compare(slash + 1u, std::string::npos, "luma.json") == 0);
            if (!top || archive_entry_filetype(entry) != AE_IFREG) continue;
            const la_int64_t size = archive_entry_size(entry);
            if (size <= 0 || size > (1 << 20)) break;
            std::string text(static_cast<std::size_t>(size), '\0');
            if (archive_read_data(reader, text.data(), text.size()) != static_cast<la_ssize_t>(text.size())) break;
            manifest = galaxy::luma::parse_manifest(text);
            break;
        }
    }
    if (!manifest || manifest->id.empty()) return peek;
    peek.id = manifest->id;
    peek.version = manifest->version;
    peek.name = manifest->name.fallback.empty() ? manifest->id : manifest->name.fallback;
    // The installed one: the folder of its id first, else any folder whose manifest has it (as import_mod finds it).
    const auto version_in = [&](const fs::path& folder) {
        const std::optional<galaxy::luma::Manifest> there = galaxy::luma::read_manifest(folder);
        return there && there->id == manifest->id ? std::optional<std::string>(there->version) : std::nullopt;
    };
    std::optional<std::string> found;
    if (fs::is_directory(mods_folder / from_utf8(folder_name(manifest->id)), error)) {
        found = version_in(mods_folder / from_utf8(folder_name(manifest->id)));
        if (found) peek.folder = folder_name(manifest->id);
    }
    std::error_code walk_error;
    for (auto it = fs::directory_iterator(mods_folder, walk_error); !found && !walk_error && it != fs::directory_iterator();
         it.increment(walk_error)) {
        const std::string name = utf8(it->path().filename());
        if (name.empty() || name.front() == '.' || !it->is_directory(error)) continue;
        found = version_in(it->path());
        if (found) peek.folder = name;
    }
    if (found) peek.installed = *found;
    return peek;
}

std::vector<ShippedMod> install_shipped_mods(const fs::path& shipped, const fs::path& mods_folder) {
    std::vector<ShippedMod> done;
    std::error_code error;
    if (shipped.empty() || mods_folder.empty() || !fs::is_directory(shipped, error)) return done;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(shipped, error), end; !error && it != end; it.increment(error)) {
        std::error_code kind;
        if (it->is_regular_file(kind) && lower(galaxy::path_text(it->path().extension())) == ".luma") files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    std::vector<std::string> installed;
    std::set<std::string> shipped_ids;
    for (const fs::path& file : files) {
        const ImportPeek peek = peek_import(file, mods_folder);
        if (!peek.id.empty()) shipped_ids.insert(peek.id);
        if (!peek.id.empty() && !peek.installed.empty() && galaxy::luma::compare_versions(peek.installed, peek.version) >= 0) {
            continue;  // the player has this version or a later one
        }
        ShippedMod mod{galaxy::path_text(file.filename()), peek.id, peek.version, false, {}};
        const ImportResult result = import_mod(file, mods_folder);
        mod.ok = result.ok;
        if (result.ok) {
            mod.id = result.id;
            installed.push_back(result.id);
            shipped_ids.insert(result.id);
        } else {
            mod.message = result.message;
        }
        done.push_back(std::move(mod));
    }
    if (!installed.empty()) {
        std::vector<ModInfo> mods = scan_mods();
        for (ModInfo& mod : mods) {
            if (std::find(installed.begin(), installed.end(), mod.id) != installed.end()) record_code_answer(mod, true);
        }
        (void)save_mod_settings(mods);
    }
    set_shipped_mods(std::move(shipped_ids));
    return done;
}

void note_shipped_mods(const fs::path& shipped, const fs::path& mods_folder) {
    std::set<std::string> shipped_ids;
    std::error_code error;
    if (!shipped.empty() && fs::is_directory(shipped, error)) {
        for (fs::directory_iterator it(shipped, error), end; !error && it != end; it.increment(error)) {
            std::error_code kind;
            if (!it->is_regular_file(kind) || lower(galaxy::path_text(it->path().extension())) != ".luma") continue;
            const ImportPeek peek = peek_import(it->path(), mods_folder);
            if (!peek.id.empty()) shipped_ids.insert(peek.id);
        }
    }
    set_shipped_mods(std::move(shipped_ids));
}

bool remove_mod(const fs::path& mods_folder, const std::string& id, std::string* message) {
    // A folder in the mods folder by its name: nothing else (no path, no folder Nebula keeps there).
    std::error_code error;
    if (id.empty() || id.front() == '.' || id.find_first_of("/\\:") != std::string::npos ||
        !fs::is_directory(mods_folder / from_utf8(id), error)) {
        if (message != nullptr) *message = "NO MOD: " + id;
        return false;
    }
    const fs::path folder = mods_folder / from_utf8(id);
    // What goes with it: an update that waits, and the start's report. (A pack's folder is one above its members' reports.)
    const auto gone = [&] {
        fs::remove_all(pending_folder(mods_folder, id), error);
        const bool pack = utf8(mods_folder.filename()) == "packs";
        forget_checks(pack ? mods_folder.parent_path() : mods_folder, id);
    };
#if defined(_WIN32)
    // To the recycle bin, so it can be restored.
    std::wstring from = folder.wstring();
    from.push_back(L'\0');
    SHFILEOPSTRUCTW operation{};
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.c_str();
    operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    if (SHFileOperationW(&operation) == 0 && !operation.fAnyOperationsAborted && !fs::exists(folder, error)) {
        gone();
        if (message != nullptr) *message = "MOVED TO THE RECYCLE BIN: " + id;
        return true;
    }
#endif
    // Moved aside first, so a folder whose files are open is left whole rather than half removed.
    const fs::path aside = staging_folder(mods_folder, id + "-removed");
    io::Patience soon{std::chrono::milliseconds(500)};  // the player waits for the answer
    io::move_path(folder, aside, error, soon);
    if (error) {
        if (message != nullptr) *message = "IN USE: " + id + ". CLOSE ANY PROGRAM USING ITS FILES AND TRY AGAIN";
        return false;
    }
    gone();
    fs::remove_all(aside, error);
    if (message != nullptr) *message = "REMOVED: " + id;
    return true;
}

bool remove_pack(const fs::path& mods_folder, const std::string& pack_id, std::string* message) {
    // The packs folder holds packs as the mods folder holds mods, with the same staging and pending names.
    return remove_mod(packs_folder(mods_folder), pack_id, message);
}

namespace {

void apply_pending_in(const fs::path& mods_folder);

}  // namespace

void apply_pending_updates(const fs::path& mods_folder) {
    apply_pending_in(mods_folder);
    std::error_code error;
    const fs::path packs = packs_folder(mods_folder);
    if (fs::is_directory(packs, error)) apply_pending_in(packs);
}

namespace {

void apply_pending_in(const fs::path& mods_folder) {
    std::error_code error;
    std::vector<std::pair<fs::path, std::string>> waiting;
    // What an import or removal that was cut off (the game closed or crashed during it) left, by another run: its
    // staging folders (".importing-<id>-<run>-<n>"). A mod moved aside for its update ("<id>-previous") goes back when
    // the update never took its place; the rest is removed.
    std::vector<fs::path> leftovers;
    std::vector<std::pair<fs::path, std::string>> set_aside;
    for (auto it = fs::directory_iterator(mods_folder, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = utf8(it->path().filename());
        std::error_code type_error;
        if (name.starts_with(".update-") && name.size() > 8u && it->is_directory(type_error)) {
            waiting.emplace_back(it->path(), name.substr(8u));
            continue;
        }
        if (!name.starts_with(".importing-")) continue;
        const std::size_t counter = name.rfind('-');
        const std::size_t run = counter == std::string::npos || counter == 0u ? std::string::npos : name.rfind('-', counter - 1u);
        if (run == std::string::npos || run < 11u) continue;
        const std::string run_text = name.substr(run + 1u, counter - run - 1u);
        if (run_text.empty() || run_text.size() > 19u || run_text.find_first_not_of("0123456789") != std::string::npos ||
            process_running(std::stoull(run_text))) {
            continue;  // not a staging folder's name, or a run still going (this one's own import too)
        }
        const std::string what = name.substr(11u, run - 11u);
        if (what.ends_with("-previous") && what.size() > 9u) {
            set_aside.emplace_back(it->path(), what.substr(0u, what.size() - 9u));
        } else {
            leftovers.push_back(it->path());
        }
    }
    io::Patience patience{std::chrono::milliseconds(2000)};  // for the whole start
    for (const auto& [aside, id] : set_aside) {
        // The player's only copy while no folder has the mod's name: one that cannot be moved now stays for the next start.
        std::error_code move_error;
        const fs::path folder = mods_folder / from_utf8(id);
        if (fs::exists(folder, move_error)) {
            leftovers.push_back(aside);
        } else if (!move_error) {
            io::move_path(aside, folder, move_error, patience);
            if (move_error) {
                std::fprintf(stderr, "[mods] %s could not go back into its folder after an update that was cut off (%s): it goes back at the next start\n",
                             id.c_str(), move_error.message().c_str());
            }
        }
    }
    for (const fs::path& leftover : leftovers) {
        std::error_code remove_error;
        fs::remove_all(leftover, remove_error);
    }
    for (const auto& [update, id] : waiting) {
        const fs::path folder = mods_folder / from_utf8(id);
        const fs::path previous = staging_folder(mods_folder, id + "-previous");
        std::error_code move_error;
        if (fs::exists(folder, move_error)) {
            io::move_path(folder, previous, move_error, patience);
            if (move_error) continue;  // still in use: the next start
        }
        io::move_path(update, folder, move_error, patience);
        if (move_error) {
            io::move_path(previous, folder, move_error);
            continue;
        }
        fs::remove_all(previous, move_error);
    }
}

}  // namespace

}  // namespace galaxy::mods
