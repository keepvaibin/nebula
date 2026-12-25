// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// NVIDIA DLSS (with Ray Reconstruction and Frame Generation) and Intel XeSS, installed on the player's request from their
// makers' releases on GitHub, and the ray tracing denoiser, NVIDIA NRD, from Nebula's own release: Nebula's package holds
// none of them. Only the files the runtime loads are read out of each release zip (ranged requests; on Linux and macOS, where
// the denoiser is the one package, its small zip whole), and each must match its SHA-256. One job runs at a time, on its own
// thread; a package asked for while another downloads waits its turn. What a dropped connection left is continued from its length.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace galaxy::vendor_download {

enum class Package : unsigned { Dlss, Xess, Nrd };
enum class State : unsigned { Idle, Running, Done, Failed, Canceled };
// What the player can use of a package. A package grows (Ray Reconstruction came after DLSS): a player who has the older
// files keeps what they run and is offered only what is missing.
enum class Feature : unsigned { DlssUpscaling, DlssRayReconstruction, DlssFrameGeneration, Xess, NrdDenoiser };
// Why a download ended without its files.
enum class Failure : unsigned {
    None,
    Offline,   // no answer, or the connection kept breaking
    Refused,   // the server answered with an error
    NoRoom,    // the disk has too little free space
    Checksum,  // the bytes are not the pinned file's, twice
    Disk,      // the folder cannot be written
};

// What a download of the whole package reads, in megabytes; 0 where this system has none of it.
[[nodiscard]] unsigned download_megabytes(Package package);
// What a download into `directory` still has to read, in megabytes (0: the package is whole; never 0 while a file is missing).
[[nodiscard]] unsigned missing_megabytes(Package package, const std::filesystem::path& directory);
// Every file of the package, or of one feature of it, is there and is the pinned one. A file is hashed once for each size
// and change time it is seen with.
[[nodiscard]] bool installed(Package package, const std::filesystem::path& directory);
[[nodiscard]] bool installed(Feature feature, const std::filesystem::path& directory);
// `file` is the pinned file of its name in `package`, read now (no memory of an earlier look). Whoever loads it holds it
// against writes first: any program can write to the folder it lies in.
[[nodiscard]] bool is_pinned(Package package, const std::filesystem::path& file);

// The denoiser is there, in the program's folder or the player's (nrd_library.h).
[[nodiscard]] bool nrd_installed();

// Starts the download of what is missing into `directory`, or queues it behind the one that runs. False when this package
// already downloads or waits.
bool start(Package package, const std::filesystem::path& directory);
// Asks the running job to stop, ends the read it waits in, and empties the queue; its partial files go.
void cancel();
struct Progress {
    State state = State::Idle;
    Package package = Package::Dlss;  // which one, while state is not Idle
    Failure failure = Failure::None;  // with Failed
    unsigned waiting = 0u;            // packages queued behind it
    std::uint64_t done_bytes = 0u;
    std::uint64_t total_bytes = 0u;
};
[[nodiscard]] Progress progress();
// After Done, Failed or Canceled: the next queued package starts, or back to Idle.
void acknowledge();
// Why the last job failed (None after one that did not); kept past acknowledge() for the message.
[[nodiscard]] Failure last_failure();

// The maker's license, read from the release zip, on its own thread. `text` is complete when ready.
struct License {
    bool ready = false;
    bool failed = false;
    std::string text;
};
void fetch_license(Package package);
[[nodiscard]] License license();

// The unit tests' hold on the machinery (vendor_download_tests.cpp): the transport, the packages and the waits replaced.
namespace detail {

// One release zip's bytes. Called from the job's thread; abort() from any.
class Source {
public:
    virtual ~Source() = default;
    enum class Open : unsigned { Ok, Offline, Refused, Aborted };
    virtual Open open(std::uint64_t offset, std::uint64_t count) = 0;
    virtual std::size_t read(void* buffer, std::size_t bytes) = 0;  // 0: the connection broke
    virtual void restart() = 0;                                     // a fresh connection for the next open
    virtual void abort() = 0;                                       // ends an open or read that waits, and refuses the next
};

struct TestPart {
    std::string entry;
    std::string file;
    std::string sha256;
    std::uint64_t size = 0u;
    std::uint64_t compressed = 0u;
    Feature feature = Feature::Xess;
};
struct TestRelease {
    std::string url;  // read over the system's own HTTP when no source is given (a test's server on 127.0.0.1)
    std::uint64_t archive_size = 0u;
    std::string license_entry;
    std::vector<TestPart> parts;
};
void use_for_test(Package package, TestRelease release, std::function<std::unique_ptr<Source>()> source);
void set_waits_for_test(std::vector<unsigned> milliseconds);
void set_free_space_for_test(std::uint64_t bytes);  // UINT64_MAX: ask the disk again
void set_online_for_test(std::function<bool()> online);  // in place of the system's own word (connectivity.h)
// The pinned list of the game's own package, whatever a test put in its place.
[[nodiscard]] std::vector<TestPart> pinned_parts(Package package);

}  // namespace detail

}  // namespace galaxy::vendor_download
