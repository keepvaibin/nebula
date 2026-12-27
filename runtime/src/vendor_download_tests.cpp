// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The downloader of DLSS, XeSS and the denoiser (galaxy/vendor_download.h) over a zip served from memory: a whole download, a
// connection that keeps breaking, a cancel while a read waits, a wrong file, a full disk, a refused request, the queue, each
// feature's own answer, and the pinned files of the releases. The denoiser also over the system's own HTTP, from a server on
// 127.0.0.1: installed, refused when its bytes are not the pinned ones, and no connection.
#include "test_file_server.h"

#include "galaxy/nrd_library.h"
#include "galaxy/sha256.h"
#include "galaxy/vendor_download.h"

#if defined(_WIN32)
#include "galaxy/render/xess_library.h"

#include <windows.h>
#endif
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace {

namespace vd = galaxy::vendor_download;
using vd::Failure;
using vd::Feature;
using vd::Package;
using vd::State;
using Open = vd::detail::Source::Open;

bool passed = true;
void check(bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAILED: " << what << '\n';
        passed = false;
    }
}

std::string sha256(const std::string& data) {
    galaxy::Sha256 hash;
    hash.update(data.data(), data.size());
    return hash.hex();
}

std::string deflated(const std::string& data) {
    z_stream stream{};
    deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&stream, static_cast<uLong>(data.size())), '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
}

// Bytes that do not pack to nothing, the same on every run.
std::string noise(std::size_t bytes, std::uint32_t seed) {
    std::string out(bytes, '\0');
    for (char& c : out) {
        seed = seed * 1664525u + 1013904223u;
        c = static_cast<char>(seed >> 24);
    }
    return out;
}

void put(std::string& to, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) to += static_cast<char>(value >> (8 * i));
}

// A release zip and its pinned list.
struct Zip {
    std::string bytes;
    std::string directory;
    vd::detail::TestRelease release;
    unsigned entries = 0u;
    void add(const std::string& entry, const char* file, const std::string& data, Feature feature) {
        const std::string packed = deflated(data);
        const std::uint32_t offset = static_cast<std::uint32_t>(bytes.size());
        put(bytes, 0x04034B50u, 4);
        put(bytes, 20u, 2);
        put(bytes, 0u, 2);
        put(bytes, 8u, 2);
        put(bytes, 0u, 4);
        put(bytes, 0u, 4);
        put(bytes, static_cast<std::uint32_t>(packed.size()), 4);
        put(bytes, static_cast<std::uint32_t>(data.size()), 4);
        put(bytes, static_cast<std::uint32_t>(entry.size()), 2);
        put(bytes, 0u, 2);
        bytes += entry + packed;
        put(directory, 0x02014B50u, 4);
        put(directory, 20u, 2);
        put(directory, 20u, 2);
        put(directory, 0u, 2);
        put(directory, 8u, 2);
        put(directory, 0u, 4);
        put(directory, 0u, 4);
        put(directory, static_cast<std::uint32_t>(packed.size()), 4);
        put(directory, static_cast<std::uint32_t>(data.size()), 4);
        put(directory, static_cast<std::uint32_t>(entry.size()), 2);
        put(directory, 0u, 2);
        put(directory, 0u, 2);
        put(directory, 0u, 2);
        put(directory, 0u, 2);
        put(directory, 0u, 4);
        put(directory, offset, 4);
        directory += entry;
        release.parts.push_back({entry, file, sha256(data), data.size(), packed.size(), feature});
        ++entries;
    }
    void close() {
        const std::uint32_t offset = static_cast<std::uint32_t>(bytes.size());
        bytes += directory;
        put(bytes, 0x06054B50u, 4);
        put(bytes, 0u, 4);
        put(bytes, entries, 2);
        put(bytes, entries, 2);
        put(bytes, static_cast<std::uint32_t>(directory.size()), 4);
        put(bytes, offset, 4);
        put(bytes, 0u, 2);
        release.archive_size = bytes.size();
        release.license_entry = "license.txt";
    }
};

// How the line behaves, shared with the connections the job opens.
struct Line {
    const std::string* bytes = nullptr;
    std::size_t breaks_after = SIZE_MAX;  // each connection gives at most this many bytes of a large range
    std::atomic<bool> offline{false};
    std::uint64_t offline_after = UINT64_MAX;  // offline by itself once so many bytes are given: no other thread has to be in time
    std::atomic<bool> refuses{false};
    std::atomic<bool> stalls{false};       // a read of a large range waits until it is aborted
    std::atomic<std::uint64_t> served{0u};  // bytes given, all connections
    std::atomic<unsigned> opened{0u};
    std::atomic<bool> waiting{false};
};

class FakeSource final : public vd::detail::Source {
public:
    explicit FakeSource(Line& line) : line_(line) {}
    Open open(std::uint64_t offset, std::uint64_t count) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (aborted_) return Open::Aborted;
        ++line_.opened;
        if (line_.offline) return Open::Offline;
        if (line_.refuses) return Open::Refused;
        at_ = offset;
        end_ = std::min<std::uint64_t>(offset + count, line_.bytes->size());
        large_ = count > 70000u;
        given_ = 0u;
        return Open::Ok;
    }
    std::size_t read(void* buffer, std::size_t bytes) override {
        std::unique_lock<std::mutex> lock(mutex_);
        if (large_ && line_.stalls && given_ != 0u) {
            line_.waiting = true;
            wake_.wait_for(lock, std::chrono::seconds(30), [&] { return aborted_; });
            return 0u;
        }
        std::uint64_t left = end_ - at_;
        if (large_ && line_.breaks_after != SIZE_MAX) left = std::min<std::uint64_t>(left, line_.breaks_after - given_);
        const std::size_t got = static_cast<std::size_t>(std::min<std::uint64_t>(left, bytes));
        std::memcpy(buffer, line_.bytes->data() + at_, got);
        at_ += got;
        given_ += got;
        if ((line_.served += got) >= line_.offline_after) line_.offline = true;
        return got;
    }
    void restart() override {}
    void abort() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        aborted_ = true;
        wake_.notify_all();
    }

private:
    Line& line_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool aborted_ = false;
    std::uint64_t at_ = 0u;
    std::uint64_t end_ = 0u;
    std::size_t given_ = 0u;
    bool large_ = false;
};

vd::Progress wait_for_end(std::chrono::milliseconds most = std::chrono::seconds(60)) {
    const auto until = std::chrono::steady_clock::now() + most;
    vd::Progress now = vd::progress();
    while (now.state == State::Running && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        now = vd::progress();
    }
    return now;
}

std::string file_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool any_partial(const std::filesystem::path& directory) {
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        const std::string name = entry.path().filename().string();
        if (name.ends_with(".partial") || name.ends_with(".unpacked")) return true;
    }
    return false;
}

void pinned_files() {
    const auto dlss = vd::detail::pinned_parts(Package::Dlss);
    const auto find = [&](const char* entry) {
        return std::find_if(dlss.begin(), dlss.end(), [&](const vd::detail::TestPart& part) { return part.entry == entry; });
    };
    const auto plugin = find("bin/x64/sl.dlss_d.dll");
    const auto model = find("bin/x64/nvngx_dlssd.dll");
    check(plugin != dlss.end() && plugin->sha256 == "026b9f4f9ea848f2f5aa0e2024fc6b1c885f57eea5d41078124dba14f873b86b" &&
              plugin->size == 437376u && plugin->compressed == 198360u && plugin->feature == Feature::DlssRayReconstruction,
          "Ray Reconstruction's plug-in is pinned");
    check(model != dlss.end() && model->sha256 == "4bc7ea5fcb2f32cf86bc2cb072e8d2860914a0be511cbdcb2fc206c1d9d83b80" &&
              model->size == 48343664u && model->compressed == 21565278u && model->feature == Feature::DlssRayReconstruction,
          "Ray Reconstruction's model is pinned");
    const auto xess = vd::detail::pinned_parts(Package::Xess);
    const auto xell = std::find_if(xess.begin(), xess.end(), [](const vd::detail::TestPart& part) { return part.entry == "bin/libxell.dll"; });
    check(xell != xess.end() && xell->sha256 == "d2030dcd694fda8f2ec7e044b13e6db8f0b56d4ba9113a5efad334e3f3ded8c7" && xell->size == 415368u &&
              xell->compressed == 137708u && xell->feature == Feature::Xess,
          "Intel XeLL's library is pinned with XeSS");
    for (const Package package : {Package::Dlss, Package::Xess}) {
        for (const vd::detail::TestPart& part : vd::detail::pinned_parts(package)) {
            check(part.sha256.size() == 64u && part.sha256.find_first_not_of("0123456789abcdef") == std::string::npos && part.size != 0u &&
                      part.compressed != 0u && (part.feature == Feature::Xess) == (package == Package::Xess),
                  part.entry + " has a SHA-256, sizes and a feature of its package");
        }
    }
    // The denoiser's list is the table of its archives (nrd_packages.h), the library last.
    const auto nrd = vd::detail::pinned_parts(Package::Nrd);
    if (const galaxy::NrdPackage* const table = galaxy::nrd_package(); table != nullptr) {
        check(nrd.size() == 3u && nrd.back().file == table->files[0].name && nrd.back().sha256 == table->files[0].sha256,
              "the denoiser's library is its table's, and it comes last");
        for (const vd::detail::TestPart& part : nrd) {
            check(part.entry == part.file && part.sha256.size() == 64u && part.sha256.find_first_not_of("0123456789abcdef") == std::string::npos &&
                      part.size != 0u && part.compressed != 0u && part.feature == Feature::NrdDenoiser,
                  part.entry + " has a SHA-256 and sizes");
        }
        const std::string url = table->url;
        check(url.starts_with("https://github.com/keepvaibin/nebula/releases/download/") && url.ends_with(".zip") && std::strlen(table->sha256) == 64u,
              "the denoiser comes from Nebula's own release over HTTPS");
        check(vd::download_megabytes(Package::Nrd) == 1u, "the denoiser reads 1 MB, not " + std::to_string(vd::download_megabytes(Package::Nrd)));
    } else {
        check(nrd.empty() && vd::download_megabytes(Package::Nrd) == 0u, "no denoiser is offered where none is made");
    }
    check(vd::download_megabytes(Package::Dlss) == 58u, "DLSS with Ray Reconstruction reads 58 MB, not " + std::to_string(vd::download_megabytes(Package::Dlss)));
    // What a folder of before Ray Reconstruction is asked to download: its two files, 22 MB of the 58.
    std::uint64_t reconstruction_bytes = 0u;
    for (const vd::detail::TestPart& part : dlss) {
        if (part.feature == Feature::DlssRayReconstruction) reconstruction_bytes += part.compressed;
    }
    check((reconstruction_bytes + 500000u) / 1000000u == 22u, "Ray Reconstruction alone reads 22 MB");
}

}  // namespace

// The denoiser from a server on 127.0.0.1, over the system's own HTTP and into the player's folder: what the settings menu does.
void denoiser_over_http(const std::filesystem::path& root) {
    if (galaxy::nrd_package() == nullptr) return;
    galaxy::g_launch_args.data = root / "player";
    const std::filesystem::path folder = galaxy::nrd_download_directory();
    check(folder == root / "player" / "plugins" / "nrd", "it goes to the player's own folder");
    Zip zip;
    const std::string library = noise(700000u, 11u);
    zip.add("license.txt", "NRD-LICENSE.txt", "NVIDIA's terms.\n", Feature::NrdDenoiser);
    zip.add("notice.txt", "NOTICE-NVIDIA.txt", "The notice.\n", Feature::NrdDenoiser);
    zip.add("library", galaxy::nrd_package()->files[0].name, library, Feature::NrdDenoiser);
    zip.close();
    galaxy::test::FileServer server(zip.bytes);
    check(server.listening(), "the test's server listens");
    vd::detail::TestRelease release = zip.release;
    release.url = server.url();
    vd::detail::use_for_test(Package::Nrd, release, {});
    vd::detail::set_online_for_test([] { return true; });

    // No way to the internet: said at once, and nothing is asked for or made.
    vd::detail::set_online_for_test([] { return false; });
    check(vd::start(Package::Nrd, folder), "the denoiser's download starts");
    check(wait_for_end().failure == Failure::Offline && server.requests() == 0u && !vd::nrd_installed(), "offline: told so, and no server is asked");
    vd::acknowledge();
    vd::fetch_license(Package::Nrd);
    vd::License license = vd::license();
    const auto wait_for_license = [&] {
        for (int i = 0; i < 10000 && !license.ready && !license.failed; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            license = vd::license();
        }
    };
    wait_for_license();
    check(license.failed && server.requests() == 0u, "offline: its licence cannot be read");
    vd::detail::set_online_for_test([] { return true; });

    // Other bytes than the pinned ones, in a zip that is whole: refused, and nothing of the library stays.
    Zip wrong;
    std::string changed = library;
    changed[350000] = static_cast<char>(changed[350000] ^ 1);
    wrong.add("license.txt", "NRD-LICENSE.txt", "NVIDIA's terms.\n", Feature::NrdDenoiser);
    wrong.add("notice.txt", "NOTICE-NVIDIA.txt", "The notice.\n", Feature::NrdDenoiser);
    wrong.add("library", galaxy::nrd_package()->files[0].name, changed, Feature::NrdDenoiser);
    wrong.close();
    check(wrong.bytes.size() == zip.bytes.size(), "the changed archive has the size of the right one");
    server.hold(wrong.bytes);
    vd::start(Package::Nrd, folder);
    check(wait_for_end().failure == Failure::Checksum && !vd::nrd_installed() && !std::filesystem::exists(folder / galaxy::nrd_package()->files[0].name) &&
              !any_partial(folder),
          "a library that is not the pinned one is refused and does not stay");
    vd::acknowledge();
    server.hold(zip.bytes);

    // The server says no.
    server.answer(404);
    const unsigned before = server.requests();
    vd::start(Package::Nrd, folder);
    check(wait_for_end().failure == Failure::Refused && !vd::nrd_installed(), "an archive the server does not have is told apart");
    check(server.requests() - before == 2u, "and is asked for twice, not until the player tires");
    vd::acknowledge();
    server.answer(0);

    // Whole.
    vd::fetch_license(Package::Nrd);
    license = vd::license();
    wait_for_license();
    check(license.ready && license.text == "NVIDIA's terms.\n", "its licence is read before the download");
    vd::start(Package::Nrd, folder);
    const vd::Progress end = wait_for_end();
    check(end.state == State::Done && end.done_bytes == end.total_bytes && end.package == Package::Nrd, "the denoiser's download ends whole");
    vd::acknowledge();
    check(vd::nrd_installed() && vd::installed(Package::Nrd, folder) && vd::installed(Feature::NrdDenoiser, folder) && !any_partial(folder) &&
              file_text(folder / galaxy::nrd_package()->files[0].name) == library,
          "it is installed, with its licence and notice, and nothing partial is left");
    std::filesystem::remove(folder / galaxy::nrd_package()->files[0].name);
    check(!vd::nrd_installed(), "without its library it is not installed");

    // The system says it is online and no server answers.
    server.stop();
    vd::start(Package::Nrd, folder);
    check(wait_for_end().failure == Failure::Offline && !vd::nrd_installed(), "no answer: offline");
    vd::acknowledge();
}

#if defined(_WIN32)
// XeSS's libraries come from a folder any program can write (xess_library.h): only the pinned file of that name loads,
// signed by someone else or not, and what it imports is never taken from that folder. `probe` imports `dependency`
// (windows_paths_probe.cpp).
void loads_only_the_pinned_file(const std::filesystem::path& root, const std::filesystem::path& probe,
                                const std::filesystem::path& dependency) {
    const auto folder = root / "xess-load";
    std::filesystem::create_directories(folder);
    const auto load = [&](const wchar_t* name) { return galaxy::render::xess_library::load_pinned(folder.wstring(), name); };
    const auto pin = [](std::initializer_list<std::pair<const char*, std::filesystem::path>> files) {
        vd::detail::TestRelease release;
        for (const auto& [name, from] : files) {
            const std::string bytes = file_text(from);
            release.parts.push_back({"bin/x", name, sha256(bytes), bytes.size(), 0u, Feature::Xess});
        }
        vd::detail::use_for_test(Package::Xess, std::move(release), [] { return std::unique_ptr<vd::detail::Source>{}; });
    };

    // Another maker's signed library under Intel's name.
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    std::filesystem::copy_file(std::filesystem::path(system) / "vcruntime140.dll", folder / "libxess.dll");
    pin({{"libxess.dll", probe}});
    const HMODULE strange = load(L"libxess.dll");
    check(strange == nullptr, "a signed library that is not the pinned one is not loaded");
    if (strange != nullptr) FreeLibrary(strange);

    // The pinned library, with something of its own planted beside it under the name it imports.
    std::filesystem::copy_file(probe, folder / "libxess.dll", std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(dependency, folder / dependency.filename());
    const HMODULE pinned = load(L"libxess.dll");
    const HMODULE beside = GetModuleHandleW(dependency.filename().c_str());
    wchar_t taken[1024]{};
    if (beside != nullptr) GetModuleFileNameW(beside, taken, 1024);
    check(beside == nullptr || !std::filesystem::equivalent(std::filesystem::path(taken).parent_path(), folder),
          "what the pinned library imports is not taken from the XeSS folder");
    if (pinned != nullptr) FreeLibrary(pinned);

    // The pinned library loads when what it imports is met (here: already in the process).
    const HMODULE first = LoadLibraryW(dependency.c_str());
    const HMODULE whole = load(L"libxess.dll");
    check(first != nullptr && whole != nullptr && GetProcAddress(whole, "galaxy_paths_probe_value") != nullptr,
          "the pinned library loads");
    if (whole != nullptr) FreeLibrary(whole);
    if (first != nullptr) FreeLibrary(first);
}

#endif

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
#else
int main() {
#endif
    pinned_files();  // before the packages are replaced

    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / ("nebula-vendor-tests-" + std::to_string(galaxy::current_process_id()));
    std::filesystem::remove_all(root);
    vd::detail::set_waits_for_test({1u, 1u, 1u, 1u});

    Zip dlss;
    const std::string upscaler = noise(900000u, 7u), reconstruction = noise(1500000u, 8u), generation = noise(300000u, 9u);
    dlss.add("license.txt", "license.txt", "The maker's terms.\n", Feature::DlssUpscaling);
    dlss.add("bin/x64/sl.dlss.dll", "sl.dlss.dll", upscaler, Feature::DlssUpscaling);
    dlss.add("bin/x64/nvngx_dlssd.dll", "nvngx_dlssd.dll", reconstruction, Feature::DlssRayReconstruction);
    dlss.add("bin/x64/sl.dlss_g.dll", "sl.dlss_g.dll", generation, Feature::DlssFrameGeneration);
    dlss.close();
    Zip xess;
    xess.add("license.txt", "LICENSE.txt", "Intel's terms.\n", Feature::Xess);
    xess.add("bin/libxess.dll", "libxess.dll", noise(400000u, 10u), Feature::Xess);
    xess.close();
    Line line;
    line.bytes = &dlss.bytes;
    Line xess_line;
    xess_line.bytes = &xess.bytes;
    const auto use = [&](Line& from) { return [&from] { return std::make_unique<FakeSource>(from); }; };
    vd::detail::use_for_test(Package::Dlss, dlss.release, use(line));
    vd::detail::use_for_test(Package::Xess, xess.release, use(xess_line));

    // A whole download, and each feature's own answer.
    {
        const auto folder = root / "whole";
        check(!vd::installed(Package::Dlss, folder) && vd::missing_megabytes(Package::Dlss, folder) == 3u, "nothing there: the whole package is missing");
        check(vd::start(Package::Dlss, folder), "a download starts");
        check(!vd::start(Package::Dlss, folder), "the same package is not started twice");
        const vd::Progress end = wait_for_end();
        check(end.state == State::Done && end.failure == Failure::None && end.done_bytes == end.total_bytes, "it ends whole");
        vd::acknowledge();
        check(vd::progress().state == State::Idle, "acknowledged: idle");
        check(file_text(folder / "nvngx_dlssd.dll") == reconstruction && file_text(folder / "sl.dlss.dll") == upscaler, "the files are the release's");
        check(vd::installed(Package::Dlss, folder) && vd::installed(Feature::DlssRayReconstruction, folder) && !any_partial(folder),
              "whole, and nothing partial left");
        // A player with the files of before Ray Reconstruction keeps DLSS, and only the rest is read.
        std::filesystem::remove(folder / "nvngx_dlssd.dll");
        check(vd::installed(Feature::DlssUpscaling, folder) && vd::installed(Feature::DlssFrameGeneration, folder) &&
                  !vd::installed(Feature::DlssRayReconstruction, folder) && !vd::installed(Package::Dlss, folder),
              "without Ray Reconstruction's file, DLSS and Frame Generation still run");
        check(vd::missing_megabytes(Package::Dlss, folder) == 2u, "only Ray Reconstruction is offered");
        const std::uint64_t before = line.served;
        vd::start(Package::Dlss, folder);
        check(wait_for_end().state == State::Done && line.served - before < reconstruction.size() + 100000u, "and only it is read");
        vd::acknowledge();
        // A folder with DLSS alone and Ray Reconstruction, no Frame Generation: only Frame Generation's file is offered and read.
        std::filesystem::remove(folder / "sl.dlss_g.dll");
        check(vd::installed(Feature::DlssUpscaling, folder) && vd::installed(Feature::DlssRayReconstruction, folder) &&
                  !vd::installed(Feature::DlssFrameGeneration, folder) && vd::missing_megabytes(Package::Dlss, folder) == 1u,
              "without Frame Generation's file, DLSS and Ray Reconstruction run and only it is offered");
        const std::uint64_t before_frames = line.served;
        vd::start(Package::Dlss, folder);
        check(wait_for_end().state == State::Done && line.served - before_frames < generation.size() + 100000u &&
                  vd::installed(Package::Dlss, folder) && vd::missing_megabytes(Package::Dlss, folder) == 0u,
              "and only it is read: the package is whole");
        vd::acknowledge();
        // Looked at by another thread first (host_main.cpp, look_at_vendor_files): the menu's question then reads nothing. Shown
        // by a file changed behind the size and time it was seen with.
        const auto ahead = root / "ahead";
        std::filesystem::copy(folder, ahead);
        std::thread([&ahead] { (void)vd::installed(Package::Dlss, ahead); }).join();
        const auto seen = std::filesystem::last_write_time(ahead / "sl.dlss.dll");
        {
            std::ofstream out(ahead / "sl.dlss.dll", std::ios::binary);
            out << std::string(upscaler.size(), 'x');
        }
        std::filesystem::last_write_time(ahead / "sl.dlss.dll", seen);
        check(vd::installed(Package::Dlss, ahead), "an answer another thread has got is in memory: nothing is read again");
        // A damaged file of the right size is not taken for the pinned one (I-17).
        std::string damaged = upscaler;
        damaged[500000] = static_cast<char>(damaged[500000] ^ 1);
        {
            std::ofstream out(folder / "sl.dlss.dll", std::ios::binary);
            out << damaged;
        }
        std::filesystem::last_write_time(folder / "sl.dlss.dll", std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));
        check(!vd::installed(Feature::DlssUpscaling, folder) && !vd::installed(Feature::DlssRayReconstruction, folder),
              "one changed bit of the same size: not installed");
    }
    // A line that breaks every 200 KB: continued each time, hardly a byte read twice (I-14).
    {
        const auto folder = root / "breaks";
        line.breaks_after = 200000u;
        const std::uint64_t before = line.served;
        vd::start(Package::Dlss, folder);
        check(wait_for_end().state == State::Done, "a line that breaks fourteen times still ends whole");
        const std::uint64_t read = line.served - before;
        check(read < dlss.bytes.size() + 200000u, "each byte is read once: " + std::to_string(read) + " of " + std::to_string(dlss.bytes.size()));
        check(file_text(folder / "nvngx_dlssd.dll") == reconstruction, "and the joined file is right");
        vd::acknowledge();
        line.breaks_after = SIZE_MAX;
    }
    // The line goes for good half-way: Offline, what came is kept, and the next start goes on from it.
    {
        const auto folder = root / "gone";
        line.breaks_after = 250000u;
        line.served = 0u;
        line.offline_after = 600000u;
        vd::start(Package::Dlss, folder);
        const vd::Progress end = wait_for_end();
        line.offline_after = UINT64_MAX;
        if (end.state == State::Failed) {
            check(end.failure == Failure::Offline && vd::last_failure() == Failure::Offline, "no line: the player reads that it is offline");
            vd::acknowledge();
            check(vd::last_failure() == Failure::Offline, "the reason stays after the acknowledgement");
            line.offline = false;
            line.breaks_after = SIZE_MAX;
            const std::uint64_t before = line.served;
            vd::start(Package::Dlss, folder);
            check(wait_for_end().state == State::Done && line.served - before < dlss.bytes.size() - 150000u, "try again goes on from the kept part");
        } else {
            check(false, "the line was cut, so the download must fail");
        }
        vd::acknowledge();
        line.offline = false;
        line.breaks_after = SIZE_MAX;
    }
    // Cancel while a read waits: it ends at once, and its partial files go (I-15).
    {
        const auto folder = root / "cancel";
        line.stalls = true;
        line.waiting = false;
        vd::start(Package::Dlss, folder);
        for (int i = 0; i < 5000 && !line.waiting; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(line.waiting, "the read waits");
        const auto asked = std::chrono::steady_clock::now();
        vd::cancel();
        const vd::Progress end = wait_for_end();
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - asked).count();
        check(end.state == State::Canceled && took < 1000, "a cancel ends the waiting read: " + std::to_string(took) + " ms");
        check(!any_partial(folder), "a cancelled download leaves no partial file");
        vd::acknowledge();
        line.stalls = false;
    }
    // Cancel during the wait between two tries.
    {
        vd::detail::set_waits_for_test({60000u, 60000u});
        line.offline = true;
        const unsigned opened = line.opened;
        vd::start(Package::Dlss, root / "cancel-wait");
        while (line.opened == opened) std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        vd::cancel();
        check(wait_for_end(std::chrono::seconds(3)).state == State::Canceled, "a cancel ends the wait between two tries");
        vd::acknowledge();
        line.offline = false;
        vd::detail::set_waits_for_test({1u, 1u, 1u, 1u});
    }
    // Each cause has its own answer (I-16).
    {
        line.refuses = true;
        vd::start(Package::Dlss, root / "refused");
        check(wait_for_end().failure == Failure::Refused, "the server's refusal is told apart");
        vd::acknowledge();
        line.refuses = false;
        vd::detail::set_free_space_for_test(1000000u);
        const unsigned opened = line.opened;
        vd::start(Package::Dlss, root / "full");
        check(wait_for_end().failure == Failure::NoRoom && line.opened == opened, "too little room is said before anything is read");
        vd::acknowledge();
        vd::detail::set_free_space_for_test(UINT64_MAX);
        std::string wrong = dlss.bytes;
        // The bytes of one entry changed in the archive: unpacks wrongly or to other bytes; read twice, then refused.
        const std::size_t inside = wrong.find("bin/x64/nvngx_dlssd.dll") + 700000u;
        wrong[inside] = static_cast<char>(wrong[inside] ^ 0x10);
        Line bad;
        bad.bytes = &wrong;
        vd::detail::use_for_test(Package::Dlss, dlss.release, use(bad));
        vd::start(Package::Dlss, root / "wrong");
        check(wait_for_end().failure == Failure::Checksum, "other bytes than the pinned ones are refused");
        check(!std::filesystem::exists(root / "wrong" / "nvngx_dlssd.dll") && !any_partial(root / "wrong"), "and nothing of them stays");
        vd::acknowledge();
        vd::detail::use_for_test(Package::Dlss, dlss.release, use(line));
        {
            std::filesystem::create_directories(root);
            std::ofstream file(root / "a-file");
            file << "x";
        }
        vd::start(Package::Dlss, root / "a-file");
        check(wait_for_end().failure == Failure::Disk, "a folder that cannot be made is told apart");
        vd::acknowledge();
    }
    // XeSS asked for while DLSS loads waits its turn (I-18).
    {
        line.stalls = true;
        line.waiting = false;
        check(vd::start(Package::Dlss, root / "queue"), "DLSS starts");
        check(vd::start(Package::Xess, root / "queue-xess"), "XeSS is taken too");
        check(!vd::start(Package::Xess, root / "queue-xess"), "once");
        check(vd::progress().package == Package::Dlss && vd::progress().waiting == 1u, "it waits behind DLSS");
        line.stalls = false;
        while (!line.waiting && vd::progress().state == State::Running) std::this_thread::yield();
        if (line.waiting) {
            // The read that had begun to wait ends by its time limit in the game; here the line is let go by a cancel and a new start.
            vd::cancel();
            (void)wait_for_end();
            vd::acknowledge();
            vd::start(Package::Dlss, root / "queue");
            vd::start(Package::Xess, root / "queue-xess");
        }
        check(wait_for_end().state == State::Done && vd::progress().package == Package::Dlss, "DLSS ends first");
        vd::acknowledge();
        check(vd::progress().package == Package::Xess, "the acknowledgement starts XeSS");
        check(wait_for_end().state == State::Done && vd::installed(Package::Xess, root / "queue-xess"), "and XeSS ends whole");
        vd::acknowledge();
        check(vd::progress().state == State::Idle, "then nothing waits");
    }
    // The license.
    {
        vd::fetch_license(Package::Dlss);
        vd::License license = vd::license();
        for (int i = 0; i < 5000 && !license.ready && !license.failed; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            license = vd::license();
        }
        check(license.ready && license.text == "The maker's terms.\n", "the license is read whole");
    }
    denoiser_over_http(root);
#if defined(_WIN32)
    check(argc == 3, "the probe library and its import are given (CMakeLists.txt)");
    if (argc == 3) loads_only_the_pinned_file(root, argv[1], argv[2]);
#endif
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (passed) std::cout << "vendor download tests passed\n";
    return passed ? 0 : 1;
}
