// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// vendor_download.h.
#include "galaxy/vendor_download.h"
#include "galaxy/atomic_file.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include <winhttp.h>
#else
#include "update/update_internal.h"
#endif

#include <zlib.h>

#include "galaxy/connectivity.h"
#include "galaxy/inflate_chunk.h"
#include "galaxy/nrd_library.h"
#include "galaxy/sha256.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#pragma comment(lib, "winhttp.lib")
#endif

namespace galaxy::vendor_download {

namespace {

using Source = detail::Source;

struct Part {
    const char* entry;
    const char* file;
    const char* sha256;
    std::uint64_t size;
    std::uint64_t compressed;
    Feature feature;  // what brought it; Ray Reconstruction and Frame Generation need DLSS upscaling's files too
};

struct Release {
    const char* url;
    std::uint64_t archive_size;
    const char* license_entry;
    const Part* parts;
    std::size_t part_count;
};

constexpr Feature kUpscaling = Feature::DlssUpscaling;
constexpr Feature kReconstruction = Feature::DlssRayReconstruction;
constexpr Feature kGeneration = Feature::DlssFrameGeneration;

// Streamline's interposer and plug-ins, DLSS, DLSS Ray Reconstruction, DLSS Frame Generation, Reflex (Frame Generation
// needs it), the licenses. NVIDIA's licence for DLSS covers Ray Reconstruction: the zip holds no file of its own for it.
constexpr Part kDlssParts[] = {
    {"bin/x64/sl.interposer.dll", "sl.interposer.dll", "8c87c9499461da561edd529aa9bf7831d67d7b94ebb1c1a5ed54ef4934e1ea4c", 652928u, 284550u, kUpscaling},
    {"bin/x64/sl.common.dll", "sl.common.dll", "82924a8954dd671e09351c5de0eb87ad0eb25b944cc9f9ab955ca1d9950de15d", 843392u, 390298u, kUpscaling},
    {"bin/x64/sl.dlss.dll", "sl.dlss.dll", "73bf52c0cfaa5900a8f3f4a91306e4625e7cca696dfb305aae44c9f97b582e1f", 422016u, 194964u, kUpscaling},
    {"bin/x64/nvngx_dlss.dll", "nvngx_dlss.dll", "3975567b8943c53acce397f2b72380092f84f162d00b0d2c7d08a1025c563983", 58956912u, 31123319u, kUpscaling},
    {"bin/x64/nvngx_dlss.license.txt", "nvngx_dlss.license.txt", "3027f23ca5a46dd9cb8183fbd522983a86f64d7daac5982912bf9f214671f294", 26727u, 9256u, kUpscaling},
    {"license.txt", "streamline.license.txt", "7b6f23e7d6f3ad6292f9308d2b42cdc3d82ae4e9b2abb55f230279d83bedd43d", 1591u, 883u, kUpscaling},
    {"bin/x64/sl.dlss_d.dll", "sl.dlss_d.dll", "026b9f4f9ea848f2f5aa0e2024fc6b1c885f57eea5d41078124dba14f873b86b", 437376u, 198360u, kReconstruction},
    {"bin/x64/nvngx_dlssd.dll", "nvngx_dlssd.dll", "4bc7ea5fcb2f32cf86bc2cb072e8d2860914a0be511cbdcb2fc206c1d9d83b80", 48343664u, 21565278u, kReconstruction},
    {"bin/x64/sl.dlss_g.dll", "sl.dlss_g.dll", "f4a6b2b14dcc0b1485989e430d3b4e3a44ac1800b92ba1ad74f476e64fb2b09c", 636032u, 290880u, kGeneration},
    {"bin/x64/nvngx_dlssg.dll", "nvngx_dlssg.dll", "ff6e90eb78b827927dff5b4ecc6b1c870c2e9bca29ed9f48c7d348cc9e170b82", 7460976u, 3717448u, kGeneration},
    {"bin/x64/sl.reflex.dll", "sl.reflex.dll", "0ce9725e3e03ea9e7f81d008b57f33ee365973d2e349131c8b1c3e3378fe2db0", 388736u, 180983u, kGeneration},
    {"bin/x64/sl.pcl.dll", "sl.pcl.dll", "f13d51cfa05f4cd514df2026049e2db8adf359221713170ad386fd499915b582", 360064u, 167265u, kGeneration},
    {"bin/x64/reflex.license.txt", "reflex.license.txt", "ebf83c07fb3b2939908c3795d887afde3161c89a28ba391724efc784ce1bdabe", 20504u, 7617u, kGeneration},
};

constexpr Part kXessParts[] = {
    {"bin/libxess.dll", "libxess.dll", "251659dd84a3e84de67c886a4186e01f3eca49b00641906fe38bb6b807e5d5b7", 77795704u, 59737353u, Feature::Xess},
    // Intel XeLL, the low latency on Intel GPUs (render/vendor_latency.h): in the same SDK.
    {"bin/libxell.dll", "libxell.dll", "d2030dcd694fda8f2ec7e044b13e6db8f0b56d4ba9113a5efad334e3f3ded8c7", 415368u, 137708u, Feature::Xess},
    {"LICENSE.txt", "LICENSE.txt", "784be42c39a4a4d03cf85d88e15e59d75828fca773ce45b8dbfffbd7eaf208df", 4194u, 1970u, Feature::Xess},
    {"third-party-programs.txt", "third-party-programs.txt", "e8d8899dbfc4de0e8ca25560be9358e03c1405d7c956d20a1838c3c709b9b51c", 35788u, 9217u, Feature::Xess},
};

// The denoiser, from the table of its archives (nrd_packages.h).
constexpr const NrdPackage& kNrd = nrd_package() != nullptr ? *nrd_package() : kNrdWin64;
constexpr Part nrd_part(const NrdFile& file) { return {file.name, file.name, file.sha256, file.size, file.packed, Feature::NrdDenoiser}; }
// The library last: once it is there, its licence and its notice are.
constexpr Part kNrdParts[] = {nrd_part(kNrd.files[1]), nrd_part(kNrd.files[2]), nrd_part(kNrd.files[0])};
constexpr Release kNrdRelease =
    nrd_package() != nullptr ? Release{kNrd.url, kNrd.size, kNrd.files[1].name, kNrdParts, std::size(kNrdParts)} : Release{};

constexpr Release kReleases[] = {
    {"https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.1/streamline-sdk-v2.14.1.zip", 275994000u,
     "bin/x64/nvngx_dlss.license.txt", kDlssParts, std::size(kDlssParts)},
    {"https://github.com/intel/xess/releases/download/v3.0.2/XeSS_SDK_3.0.2.zip", 76839749u, "LICENSE.txt", kXessParts, std::size(kXessParts)},
    kNrdRelease,
};

// The unit tests' stand-ins (detail::use_for_test); none in the game.
struct TestPackage {
    detail::TestRelease release;
    std::vector<Part> parts;
    Release view{};
    std::function<std::unique_ptr<Source>()> source;
};
std::map<Package, TestPackage>& test_packages() {
    static std::map<Package, TestPackage>* const packages = new std::map<Package, TestPackage>;
    return *packages;
}

const Release& release_of(Package package) {
    const auto test = test_packages().find(package);
    return test != test_packages().end() ? test->second.view : kReleases[static_cast<unsigned>(package)];
}

#if defined(_WIN32)
// One connection, following GitHub's redirect to its storage once; ranges then go there directly.
class Remote final : public Source {
public:
    Remote(const Release& release, const std::filesystem::path&) : release_(release) {
        session_ = WinHttpOpen(L"Nebula", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0u);
        if (session_ != nullptr) {
            DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
            WinHttpSetOption(session_, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
            WinHttpSetTimeouts(session_, 30000, 30000, 30000, 30000);
        }
        address();
    }
    ~Remote() override {
        close_request();
        if (connection_ != nullptr) WinHttpCloseHandle(connection_);
        if (session_ != nullptr) WinHttpCloseHandle(session_);
    }
    Remote(const Remote&) = delete;
    Remote& operator=(const Remote&) = delete;

    // Opens [offset, offset + count).
    Open open(std::uint64_t offset, std::uint64_t count) override {
        for (int hop = 0; hop < 6; ++hop) {
            close_request();
            if (aborted_.load(std::memory_order_acquire)) return Open::Aborted;
            if (session_ == nullptr || host_.empty() || !connect()) return Open::Offline;
            const HINTERNET request =
                WinHttpOpenRequest(connection_, L"GET", path_.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   secure_ ? WINHTTP_FLAG_SECURE : 0u);
            if (request == nullptr) return Open::Offline;
            if (!hold(request)) return Open::Aborted;
            DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
            wchar_t range[80]{};
            std::swprintf(range, std::size(range), L"Range: bytes=%llu-%llu", static_cast<unsigned long long>(offset),
                          static_cast<unsigned long long>(offset + count - 1u));
            DWORD status = 0u;
            DWORD size = sizeof(status);
            if (!WinHttpSendRequest(request, range, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0u, 0u, 0u) ||
                !WinHttpReceiveResponse(request, nullptr) ||
                !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                     WINHTTP_NO_HEADER_INDEX)) {
                return aborted_.load(std::memory_order_acquire) ? Open::Aborted : Open::Offline;
            }
            if (status == 206u) return Open::Ok;
            if (status < 300u || status >= 400u) {
                std::cerr << "[download] the server answered " << status << '\n';
                return Open::Refused;
            }
            wchar_t location[4096]{};
            size = sizeof(location);
            if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &size, WINHTTP_NO_HEADER_INDEX) ||
                !follow(location, true)) {
                return Open::Refused;
            }
        }
        return Open::Refused;
    }

    std::size_t read(void* buffer, std::size_t bytes) override {
        HINTERNET request = nullptr;
        {
            const std::lock_guard<std::mutex> lock(request_mutex_);
            request = request_;
        }
        DWORD got = 0u;
        return request != nullptr && WinHttpReadData(request, buffer, static_cast<DWORD>(bytes), &got) ? got : 0u;
    }

    void restart() override {
        close_request();
        if (connection_ != nullptr) {
            WinHttpCloseHandle(connection_);
            connection_ = nullptr;
        }
        address();
    }

    // Closing the request's handle ends the send, the wait or the read another thread has on it (WinHttpCloseHandle), so a
    // cancel takes effect at once and not after the 30 s of the time limits.
    void abort() override {
        aborted_.store(true, std::memory_order_release);
        close_request();
    }

private:
    bool connect() {
        if (connection_ != nullptr) {
            return true;
        }
        connection_ = WinHttpConnect(session_, host_.c_str(), port_, 0u);
        return connection_ != nullptr;
    }
    // The request the next calls use; false, and the request closed, once the download was cancelled.
    bool hold(HINTERNET request) {
        {
            const std::lock_guard<std::mutex> lock(request_mutex_);
            if (!aborted_.load(std::memory_order_acquire)) {
                request_ = request;
                return true;
            }
        }
        WinHttpCloseHandle(request);
        return false;
    }
    void close_request() {
        HINTERNET request = nullptr;
        {
            const std::lock_guard<std::mutex> lock(request_mutex_);
            request = std::exchange(request_, nullptr);
        }
        if (request != nullptr) WinHttpCloseHandle(request);
    }
    // The release's own address.
    void address() { (void)follow(std::wstring(release_.url, release_.url + std::char_traits<char>::length(release_.url)).c_str(), false); }
    // A redirect never leaves HTTPS.
    bool follow(const wchar_t* location, bool redirect) {
        URL_COMPONENTSW parts{};
        parts.dwStructSize = sizeof(parts);
        wchar_t host[256]{};
        wchar_t path[3800]{};
        wchar_t extra[2048]{};
        parts.lpszHostName = host;
        parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
        parts.lpszUrlPath = path;
        parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
        parts.lpszExtraInfo = extra;
        parts.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
        if (!WinHttpCrackUrl(location, 0u, 0u, &parts) || (redirect && parts.nScheme != INTERNET_SCHEME_HTTPS)) {
            return false;
        }
        if (host_ != host && connection_ != nullptr) {
            WinHttpCloseHandle(connection_);
            connection_ = nullptr;
        }
        host_ = host;
        port_ = parts.nPort;
        secure_ = parts.nScheme == INTERNET_SCHEME_HTTPS;
        path_ = std::wstring(path) + extra;
        return true;
    }

    const Release& release_;
    HINTERNET session_ = nullptr;
    HINTERNET connection_ = nullptr;
    std::mutex request_mutex_;
    HINTERNET request_ = nullptr;
    std::atomic<bool> aborted_{false};
    std::wstring host_;
    std::wstring path_;
    INTERNET_PORT port_ = INTERNET_DEFAULT_HTTPS_PORT;
    bool secure_ = true;
};
#else
// The update check's own HTTPS (update/update_internal.h: libcurl, NSURLSession) gives a file and not a part of one: the zip is
// read whole into `file`, going on from where a connection broke, and its ranges come from there. The file goes with it.
class Remote final : public Source {
public:
    Remote(const Release& release, std::filesystem::path file) : release_(release), file_(std::move(file)) {}
    ~Remote() override {
        input_.close();
        std::error_code error;
        std::filesystem::remove(file_, error);
    }
    Remote(const Remote&) = delete;
    Remote& operator=(const Remote&) = delete;

    Open open(std::uint64_t offset, std::uint64_t) override {
        if (!whole_) {
            if (aborted_.load(std::memory_order_acquire)) return Open::Aborted;
            const int status =
                update::detail::platform_transport().download(release_.url, file_, release_.archive_size, aborted_, [](std::uint64_t) {});
            if (aborted_.load(std::memory_order_acquire)) return Open::Aborted;
            std::error_code error;
            whole_ = std::filesystem::file_size(file_, error) == release_.archive_size && !error;
            if (!whole_) {
                if (status > 0) std::cerr << "[download] the server answered " << status << '\n';
                return status < 0 && status != -2 ? Open::Offline : Open::Refused;
            }
            input_.open(file_, std::ios::binary);
        }
        input_.clear();
        input_.seekg(static_cast<std::streamoff>(offset));
        return input_ ? Open::Ok : Open::Refused;
    }
    std::size_t read(void* buffer, std::size_t bytes) override {
        input_.read(static_cast<char*>(buffer), static_cast<std::streamsize>(bytes));
        return static_cast<std::size_t>(input_.gcount());
    }
    void restart() override {}
    void abort() override { aborted_.store(true, std::memory_order_release); }

private:
    const Release& release_;
    std::filesystem::path file_;
    std::ifstream input_;
    bool whole_ = false;
    std::atomic<bool> aborted_{false};
};
#endif

std::uint32_t u16_at(const std::vector<unsigned char>& b, std::size_t i) { return b[i] | static_cast<std::uint32_t>(b[i + 1u]) << 8u; }
std::uint32_t u32_at(const std::vector<unsigned char>& b, std::size_t i) { return u16_at(b, i) | u16_at(b, i + 2u) << 16u; }

struct Entry {
    std::uint32_t method = 0u;
    std::uint64_t compressed = 0u;
    std::uint64_t size = 0u;
    std::uint64_t offset = 0u;
};

std::string file_sha256(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    Sha256 hash;
    std::vector<char> buffer(1u << 20u);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        hash.update(buffer.data(), static_cast<std::size_t>(in.gcount()));
    }
    return hash.hex();
}

std::atomic<State> s_state{State::Idle};
std::atomic<Package> s_package{Package::Dlss};
std::atomic<Failure> s_failure{Failure::None};
std::atomic<Failure> s_last_failure{Failure::None};
std::atomic<std::uint64_t> s_done{0u};
std::atomic<std::uint64_t> s_total{0u};
std::atomic<bool> s_cancel{false};

// What start, cancel and the job share. Outlives the process's static destructors, as the license store below.
struct Jobs {
    std::mutex mutex;
    std::condition_variable wake;  // a cancel ends a wait between two tries
    std::deque<std::pair<Package, std::filesystem::path>> queue;
    Source* source = nullptr;  // the running job's, for cancel to end the read it waits in
    std::vector<unsigned> waits{2000u, 5000u, 15000u, 30000u};  // before each try after the first, in milliseconds
    std::uint64_t free_space_for_test = UINT64_MAX;
    std::function<bool()> online = [] { return system_online(); };
};
Jobs& jobs() {
    static Jobs* const all = new Jobs;
    return *all;
}

// The wait before the next try, after `failed` tries in a row; false when the job was cancelled meanwhile.
bool wait_to_retry(std::size_t failed) {
    Jobs& j = jobs();
    std::unique_lock<std::mutex> lock(j.mutex);
    const unsigned wait = j.waits.empty() ? 0u : j.waits[std::min(failed, j.waits.size()) - 1u];
    return !j.wake.wait_for(lock, std::chrono::milliseconds(wait), [] { return s_cancel.load(std::memory_order_relaxed); });
}
std::size_t tries() {
    Jobs& j = jobs();
    const std::lock_guard<std::mutex> lock(j.mutex);
    return j.waits.size() + 1u;
}
// Whether the system has a way to the internet; a test's own source needs none.
bool online(Package package) {
    const auto test = test_packages().find(package);
    if (test != test_packages().end() && test->second.source) return true;
    std::function<bool()> ask;
    {
        const std::lock_guard<std::mutex> lock(jobs().mutex);
        ask = jobs().online;
    }
    return ask();
}

// `file`: where a zip read whole lies meanwhile.
std::unique_ptr<Source> source_of(Package package, const std::filesystem::path& file) {
    const auto test = test_packages().find(package);
    if (test != test_packages().end() && test->second.source) return test->second.source();
    return std::make_unique<Remote>(release_of(package), file);
}

// Outlives the process's static destructors: a detached thread may still be reading when the game exits.
struct LicenseStore {
    std::mutex mutex;
    License license;
    unsigned fetch = 0u;
};
LicenseStore& license_store() {
    static LicenseStore* const store = new LicenseStore;
    return *store;
}

// Exactly `bytes` from `offset`, a dropped connection tried again from where it broke; `why` says what stopped it. The first
// range of a download is tried twice at most: a server that never answered is not reachable, and the player is told so soon.
bool read_range(Source& remote, std::uint64_t offset, std::size_t bytes, std::vector<unsigned char>& out, Failure& why, bool first = false) {
    out.resize(bytes);
    std::size_t filled = 0u;
    const std::size_t most = first ? std::min<std::size_t>(2u, tries()) : tries();
    for (std::size_t failed = 0u; failed < most; ++failed) {
        if (failed != 0u) {
            remote.restart();
            if (!wait_to_retry(failed)) return false;
        }
        const Source::Open opened = remote.open(offset + filled, bytes - filled);
        if (opened == Source::Open::Aborted) return false;
        why = opened == Source::Open::Refused ? Failure::Refused : Failure::Offline;
        if (opened != Source::Open::Ok) continue;
        while (filled < bytes) {
            const std::size_t got = remote.read(out.data() + filled, bytes - filled);
            if (got == 0u) break;
            filled += got;
        }
        if (filled == bytes) {
            why = Failure::None;
            return true;
        }
    }
    return false;
}

bool read_directory(const Release& release, Source& remote, std::unordered_map<std::string, Entry>& entries, Failure& why) {
    const std::size_t tail_bytes = static_cast<std::size_t>(std::min<std::uint64_t>(release.archive_size, 65536u + 22u));
    std::vector<unsigned char> tail;
    if (!read_range(remote, release.archive_size - tail_bytes, tail_bytes, tail, why, true)) {
        return false;
    }
    std::size_t end = SIZE_MAX;
    for (std::size_t i = tail_bytes - 22u; i != SIZE_MAX; --i) {
        if (u32_at(tail, i) == 0x06054B50u) {
            end = i;
            break;
        }
    }
    if (end == SIZE_MAX) {
        std::cerr << "[download] the release zip has no directory\n";
        why = Failure::Checksum;
        return false;
    }
    const std::uint64_t directory_size = u32_at(tail, end + 12u);
    const std::uint64_t directory_offset = u32_at(tail, end + 16u);
    if (directory_offset + directory_size > release.archive_size) {
        why = Failure::Checksum;
        return false;
    }
    std::vector<unsigned char> directory;
    if (!read_range(remote, directory_offset, static_cast<std::size_t>(directory_size), directory, why)) {
        return false;
    }
    for (std::size_t p = 0u; p + 46u <= directory.size() && u32_at(directory, p) == 0x02014B50u;) {
        const std::size_t name = u16_at(directory, p + 28u);
        if (p + 46u + name > directory.size()) {
            break;
        }
        Entry entry;
        entry.method = u16_at(directory, p + 10u);
        entry.compressed = u32_at(directory, p + 20u);
        entry.size = u32_at(directory, p + 24u);
        entry.offset = u32_at(directory, p + 42u);
        entries[std::string(reinterpret_cast<const char*>(directory.data()) + p + 46u, name)] = entry;
        p += 46u + name + u16_at(directory, p + 30u) + u16_at(directory, p + 32u);
    }
    return true;
}

// Where the entry's own bytes start in the zip (past its local header); 0 when it cannot be read or is no entry.
std::uint64_t entry_data(Source& remote, const Entry& entry, Failure& why) {
    std::vector<unsigned char> header;
    if (!read_range(remote, entry.offset, 30u, header, why)) return 0u;
    if (u32_at(header, 0u) != 0x04034B50u) {
        why = Failure::Checksum;
        return 0u;
    }
    return entry.offset + 30u + u16_at(header, 26u) + u16_at(header, 28u);
}

// Unpacks an entry's bytes as they come: feed() false past `limit` bytes or on bytes that do not unpack, whole() once the
// stream has ended.
class Unpack {
public:
    Unpack(unsigned method, std::uint64_t limit) : method_(method), limit_(limit), out_(1u << 20u) {
        good_ = method == 0u || (method == 8u && inflateInit2(&stream_, -15) == Z_OK);
        started_ = good_ && method == 8u;
    }
    ~Unpack() {
        if (started_) inflateEnd(&stream_);
    }
    Unpack(const Unpack&) = delete;
    Unpack& operator=(const Unpack&) = delete;
    template <typename Sink>
    bool feed(unsigned char* data, std::size_t bytes, Sink&& sink) {
        if (!good_) return false;
        if (method_ == 0u) {
            produced_ += bytes;
            good_ = produced_ <= limit_;
            if (good_) sink(data, bytes);
        } else {
            good_ = inflate_chunk(stream_, data, bytes, out_, limit_, produced_, status_, sink);
        }
        return good_;
    }
    [[nodiscard]] bool whole() const { return good_ && (method_ == 0u || status_ == Z_STREAM_END); }

private:
    unsigned method_;
    std::uint64_t limit_;
    std::vector<unsigned char> out_;
    z_stream stream_{};
    std::uint64_t produced_ = 0u;
    int status_ = Z_OK;
    bool good_ = false;
    bool started_ = false;
};

// A file hashed once for each size and change time it was seen with: a damaged file of the right size is not loaded, and a
// menu that asks each frame reads nothing.
bool pinned_file(const std::filesystem::path& path, std::uint64_t size, const std::string& sha256) {
    struct Seen {
        std::uint64_t size = 0u;
        std::filesystem::file_time_type changed;
        std::string sha256;
    };
    static std::mutex* const mutex = new std::mutex;
    static std::map<std::filesystem::path, Seen>* const seen = new std::map<std::filesystem::path, Seen>;
    std::error_code error;
    if (std::filesystem::file_size(path, error) != size || error) return false;
    const std::filesystem::file_time_type changed = std::filesystem::last_write_time(path, error);
    if (error) return false;
    {
        const std::lock_guard<std::mutex> lock(*mutex);
        const auto found = seen->find(path);
        if (found != seen->end() && found->second.size == size && found->second.changed == changed) return found->second.sha256 == sha256;
    }
    Seen now{size, changed, file_sha256(path)};
    const bool good = now.sha256 == sha256;
    if (!good) std::cerr << "[download] a file of the right size is not the one Nebula knows, so it is not used\n";
    const std::lock_guard<std::mutex> lock(*mutex);
    (*seen)[path] = std::move(now);
    return good;
}

bool part_in_place(const Part& part, const std::filesystem::path& directory) {
    return pinned_file(directory / part.file, part.size, part.sha256);
}

std::uint64_t free_space(const std::filesystem::path& directory) {
    {
        const std::lock_guard<std::mutex> lock(jobs().mutex);
        if (jobs().free_space_for_test != UINT64_MAX) return jobs().free_space_for_test;
    }
    std::error_code error;
    const std::filesystem::space_info space = std::filesystem::space(directory, error);
    return error ? UINT64_MAX : space.available;  // a disk that does not say is tried
}
// A write that failed: the disk is full, or cannot be written.
Failure write_failure(const std::filesystem::path& directory) {
    return free_space(directory) < 4u * 1024u * 1024u ? Failure::NoRoom : Failure::Disk;
}

// The entry's packed bytes into `partial`, continued from what an earlier try or an earlier start left there. A try that
// brought bytes starts the count of tries again: a slow line that keeps breaking still gets there.
bool fetch_packed(Source& remote, std::uint64_t data, std::uint64_t bytes, const std::filesystem::path& partial, std::uint64_t before, Failure& why) {
    std::error_code error;
    std::uint64_t have = std::filesystem::file_size(partial, error);
    if (error) have = 0u;
    if (have > bytes) {
        std::filesystem::remove(partial, error);
        have = 0u;
    }
    std::ofstream output(partial, std::ios::binary | std::ios::app);
    if (!output) {
        why = write_failure(partial.parent_path());
        return false;
    }
    std::vector<unsigned char> in(1u << 18u);
    const std::size_t most = tries();
    std::size_t failed = 0u;  // tries in a row that brought nothing
    s_done.store(before + have, std::memory_order_relaxed);
    while (have < bytes) {
        if (failed != 0u) {
            if (failed >= most) return false;
            remote.restart();
            if (!wait_to_retry(failed)) return false;
        }
        const Source::Open opened = remote.open(data + have, bytes - have);
        if (opened == Source::Open::Aborted) return false;
        why = opened == Source::Open::Refused ? Failure::Refused : Failure::Offline;
        ++failed;
        if (opened != Source::Open::Ok) continue;
        while (have < bytes) {
            if (s_cancel.load(std::memory_order_relaxed)) return false;
            const std::size_t got = remote.read(in.data(), static_cast<std::size_t>(std::min<std::uint64_t>(in.size(), bytes - have)));
            if (got == 0u) break;
            output.write(reinterpret_cast<const char*>(in.data()), static_cast<std::streamsize>(got));
            if (!output) {
                why = write_failure(partial.parent_path());
                return false;
            }
            have += got;
            failed = 1u;  // the next try, if this one breaks, waits the shortest time
            s_done.store(before + have, std::memory_order_relaxed);
        }
        output.flush();
        if (have < bytes) std::cerr << "[download] the connection broke at " << have << " of " << bytes << " bytes; it goes on from there\n";
    }
    output.close();
    if (!output) {
        why = write_failure(partial.parent_path());
        return false;
    }
    why = Failure::None;
    return true;
}

// `partial` unpacked into `target`, whole and of the pinned hash, or not at all.
bool unpack_part(const Part& part, unsigned method, const std::filesystem::path& partial, const std::filesystem::path& target, Failure& why) {
    std::filesystem::path unpacked = target;
    unpacked += ".unpacked";
    std::error_code error;
    bool good = false;
    bool wrote = true;
    {
        std::ifstream in(partial, std::ios::binary);
        std::ofstream out(unpacked, std::ios::binary | std::ios::trunc);
        Sha256 hash;
        std::uint64_t written = 0u;
        Unpack unpack(method, part.size);
        std::vector<unsigned char> buffer(1u << 18u);
        good = in.good() && out.good();
        wrote = out.good();
        while (good && in) {
            in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const std::size_t got = static_cast<std::size_t>(in.gcount());
            if (got == 0u) break;
            good = unpack.feed(buffer.data(), got, [&](const unsigned char* bytes, std::size_t count) {
                out.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(count));
                hash.update(bytes, count);
                written += count;
            });
        }
        out.close();
        wrote = wrote && out.good();
        good = good && wrote && unpack.whole() && written == part.size && hash.hex() == part.sha256;
    }
    if (good) {
        io::move_path(unpacked, target, error);
        if (!error) return true;
        wrote = false;
    }
    std::filesystem::remove(unpacked, error);
    why = wrote ? Failure::Checksum : write_failure(target.parent_path());
    return false;
}

bool install_part(Source& remote, const Part& part, const Entry& entry, const std::filesystem::path& directory, std::uint64_t before, Failure& why) {
    if ((entry.method != 0u && entry.method != 8u) || entry.size != part.size) {
        why = Failure::Checksum;
        return false;
    }
    const std::filesystem::path target = directory / part.file;
    std::filesystem::path partial = target;
    partial += ".partial";
    const std::uint64_t data = entry_data(remote, entry, why);
    if (data == 0u) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!fetch_packed(remote, data, entry.compressed, partial, before, why)) return false;  // what came stays for the next time
        const bool good = unpack_part(part, entry.method, partial, target, why);
        if (!good && why != Failure::Checksum) return false;
        std::error_code error;
        std::filesystem::remove(partial, error);
        if (good) return true;
        std::cerr << "[download] " << part.entry << " does not match its checksum; it is read from the start again\n";
    }
    return false;
}

void remove_partials(const Release& release, const std::filesystem::path& directory) {
    for (std::size_t i = 0u; i < release.part_count; ++i) {
        for (const char* const suffix : {".partial", ".unpacked"}) {
            std::filesystem::path file = directory / release.parts[i].file;
            file += suffix;
            std::error_code error;
            std::filesystem::remove(file, error);
        }
    }
}

void run(Package package, const std::filesystem::path& directory) {
    State finished = State::Failed;
    Failure why = Failure::Disk;
    const Release& release = release_of(package);
    try {
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        std::vector<const Part*> missing;
        std::uint64_t total = 0u;
        std::uint64_t unpacked = 0u;
        std::uint64_t largest = 0u;
        for (std::size_t i = 0u; i < release.part_count; ++i) {
            const Part& part = release.parts[i];
            if (part_in_place(part, directory)) continue;
            missing.push_back(&part);
            total += part.compressed;
            unpacked += part.size;
            largest = std::max(largest, part.compressed);
        }
        s_total.store(total, std::memory_order_relaxed);
        s_done.store(0u, std::memory_order_relaxed);
        bool good = std::filesystem::is_directory(directory, error);
        if (good && !missing.empty() && free_space(directory) < unpacked + largest) {
            why = Failure::NoRoom;
            good = false;
        }
        if (good && !missing.empty() && !online(package)) {
            why = Failure::Offline;
            good = false;
        }
        if (good && !missing.empty()) {
            const std::unique_ptr<Source> remote = source_of(package, directory / "release.zip.partial");
            {
                const std::lock_guard<std::mutex> lock(jobs().mutex);
                jobs().source = remote.get();
            }
            struct LetGo {
                ~LetGo() {
                    const std::lock_guard<std::mutex> lock(jobs().mutex);
                    jobs().source = nullptr;
                }
            } const let_go;
            std::unordered_map<std::string, Entry> entries;
            why = Failure::Offline;
            good = !s_cancel.load(std::memory_order_acquire) && read_directory(release, *remote, entries, why);
            std::uint64_t before = 0u;
            for (const Part* const part : missing) {
                if (!good) break;
                const auto found = entries.find(part->entry);
                if (found == entries.end()) {
                    why = Failure::Checksum;
                    good = false;
                    break;
                }
                good = install_part(*remote, *part, found->second, directory, before, why);
                before += part->compressed;
            }
        }
        finished = good ? State::Done : s_cancel.load(std::memory_order_acquire) ? State::Canceled : State::Failed;
    } catch (const std::exception& error) {
        std::cerr << "[download] " << error.what() << '\n';
        why = Failure::Disk;
    }
    if (finished == State::Canceled) remove_partials(release, directory);
    const Failure said = finished == State::Failed ? why : Failure::None;
    s_failure.store(said, std::memory_order_relaxed);
    s_last_failure.store(said, std::memory_order_relaxed);
    s_state.store(finished, std::memory_order_release);
}

// Under jobs().mutex, with nothing running: the job on its thread.
void begin_locked(Package package, const std::filesystem::path& directory) {
    s_cancel.store(false, std::memory_order_relaxed);
    s_done.store(0u, std::memory_order_relaxed);
    s_total.store(0u, std::memory_order_relaxed);
    s_failure.store(Failure::None, std::memory_order_relaxed);
    s_package.store(package, std::memory_order_relaxed);
    s_state.store(State::Running, std::memory_order_release);
    try {
        std::thread(run, package, directory).detach();
    } catch (const std::system_error& error) {
        std::cerr << "[download] no thread for it: " << error.what() << '\n';
        s_failure.store(Failure::Disk, std::memory_order_relaxed);
        s_last_failure.store(Failure::Disk, std::memory_order_relaxed);
        s_state.store(State::Failed, std::memory_order_release);
    }
}

bool parts_in_place(Package package, const std::filesystem::path& directory, const Feature* feature) {
    const Release& release = release_of(package);
    if (release.part_count == 0u) return false;
    for (std::size_t i = 0u; i < release.part_count; ++i) {
        const Part& part = release.parts[i];
        // Ray Reconstruction and Frame Generation run through DLSS upscaling's own files.
        if (feature != nullptr && part.feature != *feature && part.feature != Feature::DlssUpscaling) continue;
        if (!part_in_place(part, directory)) return false;
    }
    return true;
}

unsigned megabytes(std::uint64_t bytes) {
    return bytes == 0u ? 0u : std::max(1u, static_cast<unsigned>((bytes + 500'000u) / 1'000'000u));
}

}  // namespace

bool installed(Package package, const std::filesystem::path& directory) { return parts_in_place(package, directory, nullptr); }

bool installed(Feature feature, const std::filesystem::path& directory) {
    const Package package = feature == Feature::Xess ? Package::Xess : feature == Feature::NrdDenoiser ? Package::Nrd : Package::Dlss;
    return parts_in_place(package, directory, &feature);
}

bool nrd_installed() {
    const Release& release = release_of(Package::Nrd);
    if (release.part_count == 0u) return false;
    for (const std::filesystem::path& directory : nrd_directories()) {
        if (!directory.empty() && part_in_place(release.parts[release.part_count - 1u], directory)) return true;
    }
    return false;
}

bool is_pinned(Package package, const std::filesystem::path& file) {
    const Release& release = release_of(package);
    for (std::size_t i = 0u; i < release.part_count; ++i) {
        const Part& part = release.parts[i];
        if (file.filename() != part.file) continue;
        std::error_code error;
        return std::filesystem::file_size(file, error) == part.size && !error && file_sha256(file) == part.sha256;
    }
    return false;
}

unsigned download_megabytes(Package package) {
    const Release& release = release_of(package);
    std::uint64_t bytes = 0u;
    for (std::size_t i = 0u; i < release.part_count; ++i) bytes += release.parts[i].compressed;
    return megabytes(bytes);
}

unsigned missing_megabytes(Package package, const std::filesystem::path& directory) {
    const Release& release = release_of(package);
    std::uint64_t bytes = 0u;
    for (std::size_t i = 0u; i < release.part_count; ++i) {
        if (!part_in_place(release.parts[i], directory)) bytes += release.parts[i].compressed;
    }
    return megabytes(bytes);
}

bool start(Package package, const std::filesystem::path& directory) {
    Jobs& j = jobs();
    const std::lock_guard<std::mutex> lock(j.mutex);
    const State state = s_state.load(std::memory_order_acquire);
    if (state == State::Idle) {
        begin_locked(package, directory);
        return true;
    }
    if (state == State::Running && s_package.load(std::memory_order_relaxed) == package) return false;
    for (const auto& waiting : j.queue) {
        if (waiting.first == package) return false;
    }
    j.queue.emplace_back(package, directory);
    return true;
}

void cancel() {
    Jobs& j = jobs();
    const std::lock_guard<std::mutex> lock(j.mutex);
    j.queue.clear();
    s_cancel.store(true, std::memory_order_release);
    if (j.source != nullptr) j.source->abort();
    j.wake.notify_all();
}

Progress progress() {
    Progress out;
    out.state = s_state.load(std::memory_order_acquire);
    out.package = s_package.load(std::memory_order_relaxed);
    out.failure = s_failure.load(std::memory_order_relaxed);
    out.done_bytes = s_done.load(std::memory_order_relaxed);
    out.total_bytes = s_total.load(std::memory_order_relaxed);
    const std::lock_guard<std::mutex> lock(jobs().mutex);
    out.waiting = static_cast<unsigned>(jobs().queue.size());
    return out;
}

void acknowledge() {
    Jobs& j = jobs();
    const std::lock_guard<std::mutex> lock(j.mutex);
    const State state = s_state.load(std::memory_order_acquire);
    if (state != State::Done && state != State::Failed && state != State::Canceled) return;
    if (j.queue.empty()) {
        s_state.store(State::Idle, std::memory_order_release);
        return;
    }
    const auto next = std::move(j.queue.front());
    j.queue.pop_front();
    begin_locked(next.first, next.second);
}

Failure last_failure() { return s_last_failure.load(std::memory_order_relaxed); }

// The licence text is read whole into memory: an entry that inflates past this is refused.
constexpr std::uint64_t kLicenseLimit = 1u << 20u;

void fetch_license(Package package) {
    LicenseStore& store = license_store();
    unsigned fetch = 0u;
    {
        const std::lock_guard<std::mutex> lock(store.mutex);
        store.license = License{};
        fetch = ++store.fetch;
    }
    std::thread([package, &release = release_of(package), &store, fetch] {
        std::string text;
        bool good = false;
        try {
            const std::unique_ptr<Source> remote = source_of(
                package, std::filesystem::temp_directory_path() / ("nebula-license-" + std::to_string(current_process_id()) + "-" + std::to_string(fetch)));
            std::unordered_map<std::string, Entry> entries;
            Failure why = Failure::None;
            if (online(package) && read_directory(release, *remote, entries, why)) {
                const auto found = entries.find(release.license_entry);
                const bool takes = found != entries.end() && found->second.compressed != 0u && found->second.compressed <= kLicenseLimit;
                const std::uint64_t data = takes ? entry_data(*remote, found->second, why) : 0u;
                std::vector<unsigned char> packed;
                if (data != 0u && read_range(*remote, data, static_cast<std::size_t>(found->second.compressed), packed, why)) {
                    Unpack unpack(found->second.method, kLicenseLimit);
                    good = unpack.feed(packed.data(), packed.size(),
                                       [&](const unsigned char* bytes, std::size_t count) { text.append(reinterpret_cast<const char*>(bytes), count); }) &&
                           unpack.whole();
                }
            }
        } catch (const std::exception& error) {
            std::cerr << "[download] " << error.what() << '\n';
        }
        const std::lock_guard<std::mutex> lock(store.mutex);
        if (store.fetch == fetch) {
            store.license.ready = good;
            store.license.failed = !good;
            store.license.text = std::move(text);
        }
    }).detach();
}

License license() {
    LicenseStore& store = license_store();
    const std::lock_guard<std::mutex> lock(store.mutex);
    return store.license;
}

namespace detail {

void use_for_test(Package package, TestRelease release, std::function<std::unique_ptr<Source>()> source) {
    TestPackage& test = test_packages()[package];
    test.release = std::move(release);
    test.source = std::move(source);
    test.parts.clear();
    for (const TestPart& part : test.release.parts) {
        test.parts.push_back({part.entry.c_str(), part.file.c_str(), part.sha256.c_str(), part.size, part.compressed, part.feature});
    }
    test.view = {test.release.url.c_str(), test.release.archive_size, test.release.license_entry.c_str(), test.parts.data(), test.parts.size()};
}

void set_waits_for_test(std::vector<unsigned> milliseconds) {
    const std::lock_guard<std::mutex> lock(jobs().mutex);
    jobs().waits = std::move(milliseconds);
}

void set_free_space_for_test(std::uint64_t bytes) {
    const std::lock_guard<std::mutex> lock(jobs().mutex);
    jobs().free_space_for_test = bytes;
}

void set_online_for_test(std::function<bool()> online) {
    const std::lock_guard<std::mutex> lock(jobs().mutex);
    jobs().online = std::move(online);
}

std::vector<TestPart> pinned_parts(Package package) {
    const Release& release = kReleases[static_cast<unsigned>(package)];
    std::vector<TestPart> out;
    for (std::size_t i = 0u; i < release.part_count; ++i) {
        const Part& part = release.parts[i];
        out.push_back({part.entry, part.file, part.sha256, part.size, part.compressed, part.feature});
    }
    return out;
}

}  // namespace detail

}  // namespace galaxy::vendor_download
