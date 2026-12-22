// What the tests do to a file a store reads: hold it as another program does, or make the system give no answer about it.
#pragma once

#if defined(_WIN32)
#include "galaxy/windows_api.h"

#include <aclapi.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace galaxy::test {

inline std::string bytes_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

inline void put_bytes(const std::filesystem::path& file, std::string_view bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// Held: the file is there and cannot be read until this goes. Windows: a handle that shares nothing, as a virus scanner's or a sync
// client's. Elsewhere: no permission to read it (a process of the system's owner reads it anyway: ok() says whether it holds).
class Held {
public:
    explicit Held(const std::filesystem::path& file) : file_(file) {
#if defined(_WIN32)
        handle_ = CreateFileW(file.c_str(), GENERIC_READ, 0u, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
        struct stat facts {};
        held_ = stat(file.c_str(), &facts) == 0 && chmod(file.c_str(), 0) == 0;
        mode_ = facts.st_mode;
        held_ = held_ && !std::ifstream(file);
#endif
    }
    ~Held() { release(); }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

    [[nodiscard]] bool ok() const {
#if defined(_WIN32)
        return handle_ != INVALID_HANDLE_VALUE;
#else
        return held_;
#endif
    }
    void release() {
#if defined(_WIN32)
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
#else
        if (held_) (void)chmod(file_.c_str(), mode_);
        held_ = false;
#endif
    }

private:
    std::filesystem::path file_;
#if defined(_WIN32)
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    bool held_ = false;
    mode_t mode_ = 0;
#endif
};

// Hidden: the system gives no answer about the file (not even whether it is there) until this goes: access to it and to its folder
// taken away, as a network drive that answers with an error. The folder must hold nothing else the test reads meanwhile.
class Hidden {
public:
    explicit Hidden(const std::filesystem::path& file) : file_(file), folder_(file.parent_path()) {
#if defined(_WIN32)
        hidden_ = deny(file_, true) && deny(folder_, true);
#else
        struct stat facts {};
        hidden_ = stat(folder_.c_str(), &facts) == 0 && chmod(folder_.c_str(), 0) == 0;
        mode_ = facts.st_mode;
        hidden_ = hidden_ && stat(file_.c_str(), &facts) != 0;
#endif
    }
    ~Hidden() { release(); }
    Hidden(const Hidden&) = delete;
    Hidden& operator=(const Hidden&) = delete;

    [[nodiscard]] bool ok() const { return hidden_; }
    void release() {
#if defined(_WIN32)
        (void)deny(folder_, false);
        (void)deny(file_, false);
#else
        if (hidden_) (void)chmod(folder_.c_str(), mode_);
#endif
        hidden_ = false;
    }

private:
#if defined(_WIN32)
    // An empty access list of its own (nobody may), or the folder's inherited one again.
    static bool deny(const std::filesystem::path& path, bool take) {
        ACL empty{};
        if (InitializeAcl(&empty, sizeof(empty), ACL_REVISION) == FALSE) return false;
        std::wstring name = path.wstring();
        return SetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT,
                                     DACL_SECURITY_INFORMATION |
                                         (take ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION),
                                     nullptr, nullptr, &empty, nullptr) == ERROR_SUCCESS;
    }
#endif
    std::filesystem::path file_, folder_;
    bool hidden_ = false;
#if !defined(_WIN32)
    mode_t mode_ = 0;
#endif
};

}  // namespace galaxy::test
