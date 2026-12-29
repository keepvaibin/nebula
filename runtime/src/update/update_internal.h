// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What update.cpp asks of a platform (update_transport_*.cpp, update_install_*.cpp) and what the tests replace.
#pragma once

#include "galaxy/update.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::update::detail {

// Transport::fetch: the server sent the request on to an address its caller refused.
inline constexpr int kRedirectRefused = -3;

// HTTP over the platform's own stack (its TLS, its proxy settings). Status codes as HTTP gives them; a negative value for
// a request that got no answer (no network, no name, refused, timed out, canceled).
class Transport {
public:
    virtual ~Transport() = default;
    // GET `url` into `body`, at most `max_bytes` (more: -2).
    virtual int get(const std::string& url, std::string& body, std::size_t max_bytes, int timeout_ms) = 0;
    // GET `url` appended to `file` from its current length (a Range request; a 200 answer starts the file again), at most
    // `max_bytes` in all. `progress` gets the file's length.
    virtual int download(const std::string& url, const std::filesystem::path& file, std::uint64_t max_bytes,
                         const std::atomic_bool& cancel, const std::function<void(std::uint64_t)>& progress) = 0;
    // GET `url` into a new `file`, at most `max_bytes` (more: -2). At a redirect `allowed` is asked about the next address
    // before it is contacted: refused, nothing more is requested (kRedirectRefused). At most 6 redirects, https only.
    // Nothing of an answer that is no 200 is written.
    virtual int fetch(const std::string& url, const std::filesystem::path& file, std::uint64_t max_bytes,
                      const std::function<bool(const std::string&)>& allowed, const std::atomic_bool& cancel,
                      const std::function<void(std::uint64_t)>& progress) {
        (void)url, (void)file, (void)max_bytes, (void)allowed, (void)cancel, (void)progress;
        return -1;
    }
    // True when the server of `url` cannot be reached directly: no network, its name not resolving, its port refusing.
    // False when it can, or when a proxy stands between (only the request can tell then).
    virtual bool unreachable(const std::string& url) = 0;
    // POST `body` to an https `url` once (no redirect followed, the answer's body dropped), within `timeout_ms` in all:
    // the diagnostics report's send (diag_report.h). The status, or a negative value without an answer and `problem`
    // naming why (the platform's error code and no_answer_text).
    virtual int post(const std::string& url, std::string_view content_type, std::span<const std::uint8_t> body,
                     int timeout_ms, std::string& problem) {
        (void)url;
        (void)content_type;
        (void)body;
        (void)timeout_ms;
        problem = "no HTTPS client in this build";
        return -1;
    }
};

// Why a request got no answer, as every platform's report says it.
enum class NoAnswer { Other, TimedOut, NameNotFound, CannotConnect, ConnectionReset, NotSecure, NoNetwork };

[[nodiscard]] inline const char* no_answer_text(NoAnswer why) noexcept {
    switch (why) {
    case NoAnswer::TimedOut: return "timed out";
    case NoAnswer::NameNotFound: return "the server's name was not found";
    case NoAnswer::CannotConnect: return "could not connect";
    case NoAnswer::ConnectionReset: return "the connection was reset";
    case NoAnswer::NotSecure: return "no secure connection could be made";
    case NoAnswer::NoNetwork: return "no network connection";
    case NoAnswer::Other: break;
    }
    return nullptr;
}

// "<kind> error <code>", and ": <why>" when it is known.
[[nodiscard]] inline std::string no_answer_line(std::string_view kind, long long code, NoAnswer why) {
    std::string line = std::string(kind) + " error " + std::to_string(code);
    if (const char* text = no_answer_text(why)) line += std::string(": ") + text;
    return line;
}

Transport& platform_transport();

// update_probe_posix.cpp: Transport::unreachable for Linux and Apple's systems, without a proxy.
bool posix_unreachable(const std::string& url, int connect_ms);

// Where a download's answer goes in the package file, by its status, when the file already holds `have` bytes (a
// resume asked for the rest). Nothing but the package's own bytes reaches the file (P-307): an error page never does.
enum class BodyPlace {
    Append,     // 206, the rest after what the file holds; or a 200 to a download from the start
    FromStart,  // a 200 to a resume: the whole file again, so the file is emptied first
    Nothing,    // any other status: the file is left as it is and the status returned
};
[[nodiscard]] constexpr BodyPlace package_body_place(int status, std::uint64_t have) noexcept {
    if (status == 206) return BodyPlace::Append;
    if (status == 200) return have > 0u ? BodyPlace::FromStart : BodyPlace::Append;
    return BodyPlace::Nothing;
}

// The waits between an install's tries that bring nothing, one for each, in milliseconds (the tests shorten them), and the
// free space of a folder's disk (UINT64_MAX when it does not say).
std::vector<unsigned> install_waits();
void set_install_waits_for_tests(std::vector<unsigned> milliseconds);
[[nodiscard]] std::uint64_t free_space(const std::filesystem::path& folder);
void set_free_space_for_tests(std::uint64_t bytes);  // UINT64_MAX: ask the disk again

// The release asset this build installs ("" for none: the check is off), and the platform's install step.
std::string platform_asset(bool beta);
bool platform_can_install() noexcept;
// Puts the verified package in place of the running version, keeping the running one for rollback.
bool platform_install(const std::filesystem::path& package, std::string& error);

// The signed manifest (`<asset>.manifest`, key=value lines; a CR before the newline is dropped, a repeated key keeps the
// last): the release's version, the package's SHA-256 and size, and the asset it was signed for, `asset=` +
// platform_asset's name. One key signs every platform's manifest, so the name is what ties one to this build.
struct Manifest {
    std::string version;
    std::string sha256;
    std::string asset;
    std::uint64_t size = 0;
};
Manifest parse_manifest(std::string_view text);
// Whether an install takes `manifest` for the release `version` over `installed` with this build's `asset`: the same
// version, newer than the installed one (no replay, no downgrade), a 64-digit SHA-256, a size within the bound, and the
// same asset name (a manifest of another platform's or channel's package, or one without a name, is refused).
bool manifest_takes(const Manifest& manifest, std::string_view version, std::string_view installed, std::string_view asset);

// Before every update outside Windows: the saves, the settings and the mods' small files copied to
// <data>/update-backup/<version>_<yyyyMMdd-HHmmss>, the version that runs now and when, whole or not at all. The three newest copies
// stay, and the log names them; a copy with the same bytes as the one before it takes that one's place. A copy that fails is said in
// the log and stops nothing.
void keep_player_data(const std::filesystem::path& data, std::string_view version);
// A file or folder, and a folder with all in it, on the disk (fsync). False when one could not be.
bool flush_path(const std::filesystem::path& path) noexcept;
bool flush_tree(const std::filesystem::path& folder);

// A folder install in the layout installer/linux/install.sh makes (P-125): the program in `<root>/versions/<version>`,
// the version to start named by `<root>/current.json`, started by `<root>/nebula-launch`. The root of `program` (the
// running program's folder), or empty when it is not one.
std::filesystem::path versioned_root(const std::filesystem::path& program);
// The unpacked package `unpacked` (package-linux.sh's: files/ the program, support/VERSION, support/nebula-launch,
// support/uninstall.sh) put in `root` as install.sh would update it, beside the running version `running`, which is
// kept and becomes current.json's "previous": the program copied to versions/<version>.new and renamed into place, the
// two scripts replaced each by one rename, then current.json written atomically; the versions other than these two go.
// Each version folder holds the list of its files (nebula-files.txt); only listed files are ever removed.
// Before current.json is written a failure leaves the install as it was (the running version still the one started).
bool install_versioned(const std::filesystem::path& root, const std::filesystem::path& unpacked, std::string_view running,
                       std::string& error);

// Tests: a transport, a data folder and a clock of theirs; reset forgets this process's check and install.
void set_transport_for_tests(Transport* transport);
void set_data_directory_for_tests(const std::filesystem::path& directory);
void reset_for_tests();
// Tests: verify_signature against this modulus (base64, exponent 65537); empty = the release key again.
void set_release_key_for_tests(std::string_view modulus_base64);
std::string_view release_key_modulus();

// SHA-256 (FIPS 180-4).
class Sha256 {
public:
    Sha256();
    void update(const void* data, std::size_t bytes);
    std::array<std::uint8_t, 32> finish();

private:
    void block(const std::uint8_t* data);
    std::array<std::uint32_t, 8> state_;
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t buffered_ = 0;
    std::uint64_t length_ = 0;
};

std::vector<std::uint8_t> base64_decode(std::string_view text, bool& ok);

// RSA PKCS#1 v1.5 SHA-256 verification against a big-endian modulus and exponent (the release key's in verify_signature).
bool verify_rsa_sha256(std::span<const std::uint8_t> modulus, std::uint32_t exponent, std::span<const std::uint8_t> digest,
                       std::span<const std::uint8_t> signature) noexcept;

}  // namespace galaxy::update::detail
