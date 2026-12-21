// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The update's install step on Linux, for the two ways Nebula is installed:
// - An AppImage, replaced in place. $APPIMAGE names the running file (the AppImage runtime sets it); the verified package
//   is copied beside it, made executable and flushed, the running file kept as "<name>.previous" (a hard link, so the
//   replacement below stays one atomic rename), then renamed over it.
// - install.sh's folder, for the user or portable (P-125): the verified Nebula-Linux-<arch>.tar.gz unpacked by tar into
//   a staging folder in the install folder, then put in place as install.sh updates it (install_versioned in
//   update.cpp): the new version beside the running one, current.json naming it, the running one kept as "previous".
// Anything else (a distribution's package, a build tree) has a newer package only named: the player installs it as they
// installed this one.
#include "update_internal.h"

#include "galaxy/platform_paths.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace galaxy::update::detail {

namespace {

std::filesystem::path running_appimage() {
    const char* path = std::getenv("APPIMAGE");
    if (path == nullptr || path[0] != '/') return {};
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) return {};
    return path;
}

// install.sh's install folder of the running program, empty when it is not in one.
std::filesystem::path running_folder_install() {
    try {
        return versioned_root(galaxy::program_directory());
    } catch (...) {
        return {};
    }
}

// `tar -xzf <package> -C <folder>`, found on PATH: true when it ends with status 0.
bool untar(const std::filesystem::path& package, const std::filesystem::path& folder) {
    const std::string archive = package.string(), into = folder.string();
    char* argv[] = {const_cast<char*>("tar"), const_cast<char*>("-xzf"), const_cast<char*>(archive.c_str()),
                    const_cast<char*>("-C"), const_cast<char*>(into.c_str()), nullptr};
    pid_t child = 0;
    if (posix_spawnp(&child, "tar", nullptr, nullptr, argv, environ) != 0) return false;
    int status = 0;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// The folder install's update: the package unpacked in <root>/.nebula-update, its one folder (package-linux.sh's
// Nebula-<version>-Linux-<arch>) installed, the staging folder and the package removed whatever happens.
bool install_folder(const std::filesystem::path& root, const std::filesystem::path& package, std::string& error) {
    const std::filesystem::path staging = root / ".nebula-update";
    std::error_code failure;
    std::filesystem::remove_all(staging, failure);
    std::filesystem::create_directories(staging, failure);
    std::filesystem::path unpacked;
    if (!untar(package, staging)) {
        error = "could not unpack the package (is tar installed?)";
    } else {
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(staging, failure)) {
            if (entry.is_directory(failure) && std::filesystem::is_regular_file(entry.path() / "support" / "VERSION", failure)) {
                unpacked = entry.path();
            }
        }
        if (unpacked.empty()) error = "the package has no Nebula folder";
    }
    const std::string running = galaxy::program_directory().filename().string();
    const bool installed = !unpacked.empty() && install_versioned(root, unpacked, running, error);
    std::filesystem::remove_all(staging, failure);
    if (installed) std::filesystem::remove(package, failure);
    return installed;
}

std::string arch_name() {
#if defined(__x86_64__)
    return "x86_64";
#elif defined(__aarch64__)
    return "aarch64";
#else
    return {};
#endif
}

}  // namespace

std::string platform_asset(bool beta) {
#if defined(__ANDROID__)
    (void)beta;
    return {};  // the Play Store, or the Android launcher's own path
#else
    const std::string arch = arch_name();
    if (arch.empty()) return {};
    if (!running_appimage().empty()) return std::string(beta ? "Nebula-Beta-Linux-" : "Nebula-Linux-") + arch + ".AppImage";
    // The package install.sh installed from (installer/package-linux.sh): installed by the game in install.sh's folder,
    // only named elsewhere (platform_can_install).
    return std::string(beta ? "Nebula-Beta-Linux-" : "Nebula-Linux-") + (arch == "x86_64" ? "x64" : "arm64") + ".tar.gz";
#endif
}

bool platform_can_install() noexcept {
#if defined(__ANDROID__)
    return false;
#else
    const std::filesystem::path image = running_appimage();
    if (!image.empty()) return access(image.parent_path().c_str(), W_OK) == 0;
    const std::filesystem::path root = running_folder_install();
    return !root.empty() && access(root.c_str(), W_OK) == 0 && access((root / "versions").c_str(), W_OK) == 0;
#endif
}

bool platform_install(const std::filesystem::path& package, std::string& error) {
    const std::filesystem::path image = running_appimage();
    if (image.empty()) {
        const std::filesystem::path root = running_folder_install();
        if (!root.empty()) return install_folder(root, package, error);
        error = "not running from an AppImage or an install.sh folder";
        return false;
    }
    const std::filesystem::path next = image.string() + ".next";
    const std::filesystem::path previous = image.string() + ".previous";
    std::error_code failure;
    std::filesystem::remove(next, failure);
    if (!std::filesystem::copy_file(package, next, std::filesystem::copy_options::overwrite_existing, failure)) {
        error = "could not write beside the AppImage: " + failure.message();
        return false;
    }
    const int fd = open(next.c_str(), O_RDONLY);
    const bool flushed = fd >= 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    if (!flushed || chmod(next.c_str(), 0755) != 0) {
        std::filesystem::remove(next, failure);
        error = "could not prepare the new AppImage";
        return false;
    }
    // The running version kept for rollback (rename "<name>.previous" back over it).
    std::filesystem::remove(previous, failure);
    if (link(image.c_str(), previous.c_str()) != 0) {
        std::filesystem::copy_file(image, previous, std::filesystem::copy_options::overwrite_existing, failure);
    }
    if (std::rename(next.c_str(), image.c_str()) != 0) {
        std::filesystem::remove(next, failure);
        error = "could not replace the AppImage";
        return false;
    }
    std::filesystem::remove(package, failure);
    return true;
}

}  // namespace galaxy::update::detail
