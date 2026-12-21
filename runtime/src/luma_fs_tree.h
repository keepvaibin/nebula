// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A folder held open, and what is in it reached only through it, one name at a time, never through a link (M-24). A name
// looked at and then opened again by its full path can be a link by then, and a write would land outside the mod's
// folder; here the folder is the handle, so whatever its path has become, what is written is written in it.
//
// A link is a symbolic link or a junction (on Windows any reparse point that stands for another name). Other marks a
// system keeps on a file (a cloud copy not yet on this disk) are the file itself and are opened as one.
#pragma once

#include "galaxy/path_text.h"

#include <luma_fs.h>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_paths.h"
#include <winternl.h>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace galaxy::luma_fs::tree {

// What a name is: a plain file, a plain folder, or anything else the system has (a link, a device, one it refuses to
// look at).
enum class Kind { Missing, File, Folder, Other };

// A name as the system keeps it.
using Name = std::filesystem::path::string_type;

[[nodiscard]] inline Name name_of(std::string_view text) {
    return galaxy::text_path(std::string(text)).native();
}
[[nodiscard]] inline std::string text_of(const Name& name) {
    return galaxy::path_text(std::filesystem::path(name));
}

struct Entry {
    Name name;
    std::string text;  // the name as UTF-8
    Kind kind = Kind::Missing;
    std::uint64_t size = 0;  // a file's bytes
};

namespace detail {

inline std::atomic<std::uint64_t> g_sequence{0u};

// One name, no path: a separator in it would leave the folder, a ':' names a stream of a file.
inline bool one_name(const Name& name) noexcept {
    if (name.empty() || name == Name(1u, '.') || name == Name(2u, '.')) return false;
    return std::none_of(name.begin(), name.end(), [](auto c) {
#if defined(_WIN32)
        return c == L'/' || c == L'\\' || c == L':' || c == L'\0';
#else
        return c == '/' || c == '\0';
#endif
    });
}

}  // namespace detail

#if defined(_WIN32)

namespace detail {

constexpr LONG kNameMissing = static_cast<LONG>(0xC0000034L);
constexpr LONG kNoSuchFile = static_cast<LONG>(0xC000000FL);
constexpr LONG kPathMissing = static_cast<LONG>(0xC000003AL);
constexpr LONG kNameInvalid = static_cast<LONG>(0xC0000033L);
constexpr LONG kDeletePending = static_cast<LONG>(0xC0000056L);
constexpr LONG kNameTaken = static_cast<LONG>(0xC0000035L);
constexpr LONG kAccessDenied = static_cast<LONG>(0xC0000022L);
constexpr LONG kSharing = static_cast<LONG>(0xC0000043L);

// NtCreateFile's and NtSetInformationFile's numbers (wdm.h), which the Windows SDK's headers for programs leave out.
constexpr ULONG kOpen = 1u, kCreate = 2u, kOpenIf = 3u;
constexpr ULONG kFolderOnly = 0x1u, kWriteThrough = 0x2u, kSynchronous = 0x20u, kFileOnly = 0x40u, kBackup = 0x4000u,
                kNotFollowed = 0x200000u;
constexpr int kRename = 10, kRenameEx = 65;

struct Nt {
    using Create = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, OBJECT_ATTRIBUTES*, IO_STATUS_BLOCK*, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG,
                                PVOID, ULONG);
    using Set = LONG(NTAPI*)(HANDLE, IO_STATUS_BLOCK*, PVOID, ULONG, int);
    Create create = nullptr;
    Set set = nullptr;
};

inline const Nt& nt() noexcept {
    static const Nt found = [] {
        Nt out;
        if (const HMODULE library = GetModuleHandleW(L"ntdll.dll")) {
            out.create = reinterpret_cast<Nt::Create>(reinterpret_cast<void*>(GetProcAddress(library, "NtCreateFile")));
            out.set = reinterpret_cast<Nt::Set>(reinterpret_cast<void*>(GetProcAddress(library, "NtSetInformationFile")));
        }
        return out;
    }();
    return found;
}

// A handle closed at its end.
class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE handle) noexcept : handle_(handle) {}
    Handle(Handle&& other) noexcept : handle_(std::exchange(other.handle_, INVALID_HANDLE_VALUE)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            close();
            handle_ = std::exchange(other.handle_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }
    ~Handle() { close(); }
    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }
    bool close() noexcept {
        const HANDLE handle = std::exchange(handle_, INVALID_HANDLE_VALUE);
        return handle == INVALID_HANDLE_VALUE || CloseHandle(handle) != FALSE;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

inline LONG open_name(HANDLE folder, const Name& name, ACCESS_MASK access, ULONG share, ULONG disposition, ULONG options, Handle* out) {
    if (!one_name(name) || name.size() > 0x7fffu / sizeof(wchar_t) || nt().create == nullptr) return kNameInvalid;
    UNICODE_STRING text{};
    text.Buffer = const_cast<wchar_t*>(name.data());
    text.Length = text.MaximumLength = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    OBJECT_ATTRIBUTES at{};
    at.Length = sizeof(at);
    at.RootDirectory = folder;
    at.ObjectName = &text;
    at.Attributes = 0x40u;  // OBJ_CASE_INSENSITIVE
    IO_STATUS_BLOCK said{};
    HANDLE handle = INVALID_HANDLE_VALUE;
    const LONG status = nt().create(&handle, access | SYNCHRONIZE | FILE_READ_ATTRIBUTES, &at, &said, nullptr, FILE_ATTRIBUTE_NORMAL, share,
                                    disposition, options | kSynchronous | kBackup, nullptr, 0u);
    if (status >= 0) *out = Handle(handle);
    return status;
}

// What an open name is; `marked`: it carries a mark that is no link, so its data is reached by opening it plainly.
inline Kind kind_of(HANDLE handle, bool* marked) noexcept {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag)) == FALSE) return Kind::Other;
    *marked = (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;
    if (*marked && IsReparseTagNameSurrogate(tag.ReparseTag)) return Kind::Other;
    if ((tag.FileAttributes & FILE_ATTRIBUTE_DEVICE) != 0u) return Kind::Other;
    return (tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u ? Kind::Folder : Kind::File;
}

inline bool same_file(HANDLE a, HANDLE b) noexcept {
    FILE_ID_INFO first{}, second{};
    return GetFileInformationByHandleEx(a, FileIdInfo, &first, sizeof(first)) != FALSE &&
           GetFileInformationByHandleEx(b, FileIdInfo, &second, sizeof(second)) != FALSE &&
           std::memcmp(&first, &second, sizeof(first)) == 0;
}

// Opens `name` when it is a `wanted`, never through a link. One that carries a mark is opened plainly and must then be
// the same file.
inline LONG open_plain(HANDLE folder, const Name& name, Kind wanted, ACCESS_MASK access, ULONG share, ULONG disposition, ULONG options,
                       Handle* out) {
    Handle first;
    const LONG status = open_name(folder, name, access, share, disposition, options | kNotFollowed, &first);
    if (status < 0) return status;
    bool marked = false;
    if (kind_of(first.get(), &marked) != wanted) return kAccessDenied;
    if (marked) {
        Handle second;
        const LONG again = open_name(folder, name, access, share, kOpen, options, &second);
        if (again < 0) return again;
        if (!same_file(first.get(), second.get())) return kAccessDenied;
        first = std::move(second);
    }
    *out = std::move(first);
    return status;
}

constexpr ULONG kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr ACCESS_MASK kFolderAccess = FILE_LIST_DIRECTORY | FILE_TRAVERSE;

// Gives an open file or folder the name `name` in `folder`. `replace`: over a file of that name, at once (a reader sees the
// old one or the new one).
inline LONG rename_open(HANDLE open, HANDLE folder, const Name& name, bool replace) {
    struct Info {  // FILE_RENAME_INFORMATION
        ULONG flags;
        HANDLE root;
        ULONG bytes;
        wchar_t name[1];
    };
    if (!one_name(name) || nt().set == nullptr) return kNameInvalid;
    std::vector<std::uint64_t> room((sizeof(Info) + name.size() * sizeof(wchar_t)) / sizeof(std::uint64_t) + 1u);
    Info* const info = reinterpret_cast<Info*>(room.data());
    info->root = folder;
    info->bytes = static_cast<ULONG>(name.size() * sizeof(wchar_t));
    std::memcpy(info->name, name.data(), info->bytes);
    const ULONG size = static_cast<ULONG>(offsetof(Info, name) + info->bytes + sizeof(wchar_t));
    IO_STATUS_BLOCK said{};
    LONG status = 0;
    // A program that looks at new files (a virus check) may hold one of the two for a moment.
    for (int tries = 0; tries < 20; ++tries) {
        info->flags = (replace ? 0x1u : 0u) | 0x2u;  // FILE_RENAME_REPLACE_IF_EXISTS, FILE_RENAME_POSIX_SEMANTICS
        status = nt().set(open, &said, info, size, kRenameEx);
        if (status < 0 && status != kAccessDenied && status != kSharing && status != kNameTaken) {
            info->flags = replace ? 1u : 0u;  // a file system without it (FAT): the older request, ReplaceIfExists alone
            status = nt().set(open, &said, info, size, kRename);
        }
        if (status != kAccessDenied && status != kSharing) break;
        Sleep(10);
    }
    return status;
}

inline bool remove_open(HANDLE handle) noexcept {
    FILE_DISPOSITION_INFO_EX now{};
    now.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | 0x10u;  // ..., IGNORE_READONLY_ATTRIBUTE
    if (SetFileInformationByHandle(handle, FileDispositionInfoEx, &now, sizeof(now)) != FALSE) return true;
    if (GetLastError() == ERROR_DIR_NOT_EMPTY) return false;
    FILE_BASIC_INFO basic{};
    if (GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) != FALSE && (basic.FileAttributes & FILE_ATTRIBUTE_READONLY) != 0u) {
        basic.FileAttributes &= ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY);
        (void)SetFileInformationByHandle(handle, FileBasicInfo, &basic, sizeof(basic));
    }
    FILE_DISPOSITION_INFO older{TRUE};
    return SetFileInformationByHandle(handle, FileDispositionInfo, &older, sizeof(older)) != FALSE;
}

}  // namespace detail

class Folder {
public:
    Folder() = default;
    explicit operator bool() const noexcept { return static_cast<bool>(folder_); }

    // The folder at `path`, a link there followed (a player may keep a folder elsewhere). *kind: what is there.
    static Folder root(const std::filesystem::path& path, Kind* kind) {
        Folder out;
        detail::Handle handle(CreateFileW(galaxy::windows::library_path(path.native()).c_str(), detail::kFolderAccess | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                          detail::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (!handle) {
            const DWORD why = GetLastError();
            *kind = why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND || why == ERROR_INVALID_NAME || why == ERROR_BAD_NETPATH ||
                            why == ERROR_NOT_READY || why == ERROR_BAD_PATHNAME
                        ? Kind::Missing
                        : Kind::Other;
            return out;
        }
        FILE_BASIC_INFO basic{};
        const bool is_folder = GetFileInformationByHandleEx(handle.get(), FileBasicInfo, &basic, sizeof(basic)) != FALSE &&
                               (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
        *kind = is_folder ? Kind::Folder : Kind::File;
        if (is_folder) out.folder_ = std::move(handle);
        return out;
    }

    [[nodiscard]] Kind kind(const Name& name, std::uint64_t* size = nullptr) const {
        detail::Handle handle;
        const LONG status = detail::open_name(folder_.get(), name, 0u, detail::kShareAll, detail::kOpen, detail::kNotFollowed, &handle);
        if (status < 0) {
            return status == detail::kNameMissing || status == detail::kNoSuchFile || status == detail::kPathMissing ||
                           status == detail::kNameInvalid || status == detail::kDeletePending
                       ? Kind::Missing
                       : Kind::Other;
        }
        bool marked = false;
        const Kind found = detail::kind_of(handle.get(), &marked);
        if (found == Kind::File && size != nullptr) {
            FILE_STANDARD_INFO info{};
            *size = GetFileInformationByHandleEx(handle.get(), FileStandardInfo, &info, sizeof(info)) != FALSE
                        ? static_cast<std::uint64_t>(info.EndOfFile.QuadPart)
                        : 0u;
        }
        return found;
    }

    // The plain folder `name` in this one, made when `make` and there is none; none for anything else.
    [[nodiscard]] Folder open(const Name& name, bool make) const {
        Folder out;
        (void)detail::open_plain(folder_.get(), name, Kind::Folder, detail::kFolderAccess, detail::kShareAll, make ? detail::kOpenIf : detail::kOpen,
                                 detail::kFolderOnly, &out.folder_);
        return out;
    }

    // Everything in this folder, in the order the system gives it; false when it could not be read to its end.
    [[nodiscard]] bool entries(std::vector<Entry>* out) const {
        out->clear();
        std::vector<std::uint64_t> room(8192u);
        for (bool first = true;; first = false) {
            if (GetFileInformationByHandleEx(folder_.get(), first ? FileFullDirectoryRestartInfo : FileFullDirectoryInfo, room.data(),
                                             static_cast<DWORD>(room.size() * sizeof(std::uint64_t))) == FALSE) {
                const DWORD why = GetLastError();
                return why == ERROR_NO_MORE_FILES || (first && why == ERROR_FILE_NOT_FOUND);
            }
            const std::byte* at = reinterpret_cast<const std::byte*>(room.data());
            for (;;) {
                const auto* const info = reinterpret_cast<const FILE_FULL_DIR_INFO*>(at);
                Entry entry;
                entry.name.assign(info->FileName, info->FileNameLength / sizeof(wchar_t));
                if (entry.name != L"." && entry.name != L"..") {
                    entry.text = text_of(entry.name);
                    // A marked entry's EaSize is its mark (FILE_FULL_DIR_INFO).
                    const bool link = (info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u && IsReparseTagNameSurrogate(info->EaSize);
                    entry.kind = link || (info->FileAttributes & FILE_ATTRIBUTE_DEVICE) != 0u ? Kind::Other
                                 : (info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u    ? Kind::Folder
                                                                                              : Kind::File;
                    entry.size = entry.kind == Kind::File ? static_cast<std::uint64_t>(info->EndOfFile.QuadPart) : 0u;
                    out->push_back(std::move(entry));
                }
                if (info->NextEntryOffset == 0u) break;
                at += info->NextEntryOffset;
            }
        }
    }

    // The plain file `name`, whole: LUMA_OK; LUMA_E_TOO_LARGE past `most`; LUMA_E_NOT_FOUND; LUMA_E_DENIED: a link, a
    // folder, or the system refuses it; LUMA_E_IO; LUMA_E_MEMORY. Its size and its bytes come from one handle.
    [[nodiscard]] std::int32_t read(const Name& name, std::uint64_t most, std::string* out) const {
        out->clear();
        detail::Handle file;
        const LONG status = detail::open_plain(folder_.get(), name, Kind::File, FILE_READ_DATA, detail::kShareAll, detail::kOpen, 0u, &file);
        if (status < 0) return status == detail::kNameMissing || status == detail::kNoSuchFile ? LUMA_E_NOT_FOUND : LUMA_E_DENIED;
        FILE_STANDARD_INFO info{};
        if (GetFileInformationByHandleEx(file.get(), FileStandardInfo, &info, sizeof(info)) == FALSE) return LUMA_E_IO;
        const std::uint64_t size = static_cast<std::uint64_t>(info.EndOfFile.QuadPart);
        if (size > most) return LUMA_E_TOO_LARGE;
        try {
            out->resize(static_cast<std::size_t>(size));
        } catch (...) {
            return LUMA_E_MEMORY;
        }
        for (std::size_t have = 0; have < out->size();) {
            DWORD got = 0;
            const DWORD ask = static_cast<DWORD>(std::min<std::size_t>(out->size() - have, 1u << 30u));
            if (ReadFile(file.get(), out->data() + have, ask, &got, nullptr) == FALSE || got == 0u) {
                out->clear();
                return LUMA_E_IO;  // it shrank meanwhile, or the disk failed
            }
            have += got;
        }
        return LUMA_OK;
    }

    // `bytes` as the file `name`: written whole beside it, put on the disk, then given its name in one step.
    [[nodiscard]] bool write(const Name& name, std::string_view bytes) const {
        detail::Handle file;
        for (unsigned attempt = 0; attempt < 64u && !file; ++attempt) {
            const LONG status = detail::open_name(folder_.get(), temporary(name), FILE_WRITE_DATA | DELETE, 0u, detail::kCreate,
                                                  detail::kFileOnly | detail::kWriteThrough | detail::kNotFollowed, &file);
            if (status < 0 && status != detail::kNameTaken) return false;
        }
        if (!file) return false;
        if (put(file.get(), bytes) && FlushFileBuffers(file.get()) != FALSE && detail::rename_open(file.get(), folder_.get(), name, true) >= 0) return true;
        (void)detail::remove_open(file.get());
        return false;
    }

    // `bytes` after what the file `name` holds (made when there is none), put on the disk.
    [[nodiscard]] bool append(const Name& name, std::string_view bytes) const {
        detail::Handle file;
        return detail::open_plain(folder_.get(), name, Kind::File, FILE_APPEND_DATA, detail::kShareAll, detail::kOpenIf,
                                  detail::kFileOnly | detail::kWriteThrough, &file) >= 0 &&
               put(file.get(), bytes);
    }

    // Takes `name` away, itself and never what it points to; a folder must be empty. True when it is not there any more;
    // *was (optional): it was there.
    [[nodiscard]] bool remove(const Name& name, bool* was = nullptr) const {
        if (was != nullptr) *was = false;
        detail::Handle handle;
        LONG status = detail::open_name(folder_.get(), name, DELETE | FILE_WRITE_ATTRIBUTES, detail::kShareAll, detail::kOpen, detail::kNotFollowed, &handle);
        if (status == detail::kAccessDenied) {
            status = detail::open_name(folder_.get(), name, DELETE, detail::kShareAll, detail::kOpen, detail::kNotFollowed, &handle);
        }
        if (status < 0) {
            return status == detail::kNameMissing || status == detail::kNoSuchFile || status == detail::kDeletePending;
        }
        const bool gone = detail::remove_open(handle.get());
        if (was != nullptr) *was = gone;
        return gone;
    }

    // Gives `name` the name `to_name` in `to`. Never over something there: LUMA_E_EXISTS (a name that differs from its own
    // only by case is its own).
    [[nodiscard]] std::int32_t rename(const Name& name, const Folder& to, const Name& to_name) const {
        detail::Handle handle;
        const LONG status = detail::open_name(folder_.get(), name, DELETE, detail::kShareAll, detail::kOpen, detail::kNotFollowed, &handle);
        if (status < 0) return status == detail::kNameMissing || status == detail::kNoSuchFile ? LUMA_E_NOT_FOUND : LUMA_E_IO;
        const LONG moved = detail::rename_open(handle.get(), to.folder_.get(), to_name, false);
        return moved >= 0 ? LUMA_OK : moved == detail::kNameTaken ? LUMA_E_EXISTS : LUMA_E_IO;
    }

private:
    static Name temporary(const Name& name) {
        return name + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(detail::g_sequence.fetch_add(1u) + 1u);
    }
    static bool put(HANDLE file, std::string_view bytes) noexcept {
        while (!bytes.empty()) {
            DWORD wrote = 0;
            const DWORD ask = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u << 30u));
            if (WriteFile(file, bytes.data(), ask, &wrote, nullptr) == FALSE || wrote == 0u) return false;
            bytes.remove_prefix(wrote);
        }
        return true;
    }
    detail::Handle folder_;
};

// Whether `path` itself is a link (a junction too).
[[nodiscard]] inline bool is_link(const std::filesystem::path& path) {
    const detail::Handle handle(CreateFileW(galaxy::windows::library_path(path.native()).c_str(), FILE_READ_ATTRIBUTES, detail::kShareAll, nullptr,
                                            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FILE_ATTRIBUTE_TAG_INFO tag{};
    return handle && GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &tag, sizeof(tag)) != FALSE &&
           (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u && IsReparseTagNameSurrogate(tag.ReparseTag);
}

#else

class Folder {
public:
    Folder() = default;
    Folder(Folder&& other) noexcept : folder_(std::exchange(other.folder_, -1)) {}
    Folder& operator=(Folder&& other) noexcept {
        if (this != &other) {
            if (folder_ >= 0) ::close(folder_);
            folder_ = std::exchange(other.folder_, -1);
        }
        return *this;
    }
    ~Folder() {
        if (folder_ >= 0) ::close(folder_);
    }
    explicit operator bool() const noexcept { return folder_ >= 0; }

    static Folder root(const std::filesystem::path& path, Kind* kind) {
        Folder out;
        out.folder_ = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        *kind = out ? Kind::Folder : errno == ENOENT ? Kind::Missing : errno == ENOTDIR ? Kind::File : Kind::Other;
        return out;
    }

    [[nodiscard]] Kind kind(const Name& name, std::uint64_t* size = nullptr) const {
        if (!detail::one_name(name)) return Kind::Missing;
        struct stat info {};
        if (::fstatat(folder_, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT || errno == ENAMETOOLONG ? Kind::Missing : Kind::Other;
        if (size != nullptr) *size = S_ISREG(info.st_mode) ? static_cast<std::uint64_t>(info.st_size) : 0u;
        return S_ISREG(info.st_mode) ? Kind::File : S_ISDIR(info.st_mode) ? Kind::Folder : Kind::Other;
    }

    [[nodiscard]] Folder open(const Name& name, bool make) const {
        Folder out;
        if (!detail::one_name(name)) return out;
        if (make) (void)::mkdirat(folder_, name.c_str(), 0755);
        out.folder_ = ::openat(folder_, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        return out;
    }

    [[nodiscard]] bool entries(std::vector<Entry>* out) const {
        out->clear();
        const int own = ::openat(folder_, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (own < 0) return false;
        DIR* const listing = ::fdopendir(own);
        if (listing == nullptr) {
            ::close(own);
            return false;
        }
        struct Close {
            DIR* listing;
            ~Close() { ::closedir(listing); }
        } close{listing};
        for (;;) {
            errno = 0;
            const dirent* const found = ::readdir(listing);
            if (found == nullptr) return errno == 0;
            if (std::strcmp(found->d_name, ".") == 0 || std::strcmp(found->d_name, "..") == 0) continue;
            Entry entry;
            entry.name = found->d_name;
            entry.text = entry.name;
            entry.kind = kind(entry.name, &entry.size);
            if (entry.kind != Kind::Missing) out->push_back(std::move(entry));  // gone since it was listed
        }
    }

    [[nodiscard]] std::int32_t read(const Name& name, std::uint64_t most, std::string* out) const {
        out->clear();
        if (!detail::one_name(name)) return LUMA_E_NOT_FOUND;
        // Not held up by a pipe nobody writes.
        const File file{::openat(folder_, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
        if (file.at < 0) return errno == ENOENT ? LUMA_E_NOT_FOUND : LUMA_E_DENIED;
        struct stat info {};
        if (::fstat(file.at, &info) != 0) return LUMA_E_IO;
        if (!S_ISREG(info.st_mode)) return LUMA_E_DENIED;
        if (static_cast<std::uint64_t>(info.st_size) > most) return LUMA_E_TOO_LARGE;
        try {
            out->resize(static_cast<std::size_t>(info.st_size));
        } catch (...) {
            return LUMA_E_MEMORY;
        }
        for (std::size_t have = 0; have < out->size();) {
            const ssize_t got = ::read(file.at, out->data() + have, out->size() - have);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) {
                out->clear();
                return LUMA_E_IO;
            }
            have += static_cast<std::size_t>(got);
        }
        return LUMA_OK;
    }

    [[nodiscard]] bool write(const Name& name, std::string_view bytes) const {
        if (!detail::one_name(name)) return false;
        Name beside;
        File file{-1};
        for (unsigned attempt = 0; attempt < 64u && file.at < 0; ++attempt) {
            beside = name + ".tmp." + std::to_string(::getpid()) + "." + std::to_string(detail::g_sequence.fetch_add(1u) + 1u);
            file.at = ::openat(folder_, beside.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
            if (file.at < 0 && errno != EEXIST) return false;
        }
        if (file.at < 0) return false;
        const bool whole = put(file.at, bytes) && ::fsync(file.at) == 0;
        const bool closed = ::close(std::exchange(file.at, -1)) == 0;
        if (whole && closed && ::renameat(folder_, beside.c_str(), folder_, name.c_str()) == 0) {
            (void)::fsync(folder_);  // the new name kept across a power cut
            return true;
        }
        (void)::unlinkat(folder_, beside.c_str(), 0);
        return false;
    }

    [[nodiscard]] bool append(const Name& name, std::string_view bytes) const {
        if (!detail::one_name(name)) return false;
        File file{::openat(folder_, name.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644)};
        struct stat info {};
        return file.at >= 0 && ::fstat(file.at, &info) == 0 && S_ISREG(info.st_mode) && put(file.at, bytes) && ::fsync(file.at) == 0;
    }

    [[nodiscard]] bool remove(const Name& name, bool* was = nullptr) const {
        if (was != nullptr) *was = false;
        if (!detail::one_name(name)) return true;
        const bool is_folder = kind(name) == Kind::Folder;
        const bool gone = ::unlinkat(folder_, name.c_str(), is_folder ? AT_REMOVEDIR : 0) == 0;
        if (was != nullptr) *was = gone;
        return gone || errno == ENOENT;
    }

    [[nodiscard]] std::int32_t rename(const Name& name, const Folder& to, const Name& to_name) const {
        if (!detail::one_name(name) || !detail::one_name(to_name)) return LUMA_E_NOT_FOUND;
        struct stat from {}, there {};
        if (::fstatat(folder_, name.c_str(), &from, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT ? LUMA_E_NOT_FOUND : LUMA_E_IO;
        // One file under two names by case (a file system that ignores it) is itself, not something in the way.
        if (::fstatat(to.folder_, to_name.c_str(), &there, AT_SYMLINK_NOFOLLOW) == 0 && (from.st_dev != there.st_dev || from.st_ino != there.st_ino)) {
            return LUMA_E_EXISTS;
        }
        return ::renameat(folder_, name.c_str(), to.folder_, to_name.c_str()) == 0 ? LUMA_OK : LUMA_E_IO;
    }

private:
    struct File {
        int at;
        ~File() {
            if (at >= 0) ::close(at);
        }
    };
    static bool put(int file, std::string_view bytes) noexcept {
        while (!bytes.empty()) {
            const ssize_t wrote = ::write(file, bytes.data(), bytes.size());
            if (wrote < 0 && errno == EINTR) continue;
            if (wrote <= 0) return false;
            bytes.remove_prefix(static_cast<std::size_t>(wrote));
        }
        return true;
    }
    int folder_ = -1;
};

[[nodiscard]] inline bool is_link(const std::filesystem::path& path) {
    struct stat info {};
    return ::lstat(path.c_str(), &info) == 0 && S_ISLNK(info.st_mode);
}

#endif

// Removes everything in `folder`, a link as itself. Counts the plain files removed into *files. False when anything stayed.
[[nodiscard]] inline bool empty(const Folder& folder, std::uint64_t* files) {
    std::vector<Entry> entries;
    bool ok = folder.entries(&entries);
    for (const Entry& entry : entries) {
        if (entry.kind == Kind::Folder) {
            if (const Folder inside = folder.open(entry.name, false)) ok = empty(inside, files) && ok;
        }
        bool was = false;
        ok = folder.remove(entry.name, &was) && ok;
        *files += was && entry.kind == Kind::File ? 1u : 0u;
    }
    return ok;
}

}  // namespace galaxy::luma_fs::tree
