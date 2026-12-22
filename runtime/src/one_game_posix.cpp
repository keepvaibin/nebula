#include "galaxy/one_game.h"

#include "galaxy/atomic_file.h"

#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <thread>
#include <unistd.h>

namespace galaxy::one_game {
namespace {

namespace fs = std::filesystem;

constexpr const char* kLockName = ".running";
constexpr const char* kAskName = ".open";
constexpr std::chrono::milliseconds kLook{50};

int g_lock = -1;     // held for the run; closed by the system at the end, and by a start-again's exec
fs::path g_folder;   // the folder it is in

// False when another process has it.
bool lock(const fs::path& folder) {
    if (g_lock >= 0) return true;
    const int file = open((folder / kLockName).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (file < 0) return true;
    int result = 0;
    do {
        result = flock(file, LOCK_EX | LOCK_NB);
    } while (result != 0 && errno == EINTR);
    if (result != 0) {
        const bool held = errno == EWOULDBLOCK;
        close(file);
        return !held;
    }
    g_lock = file;
    g_folder = folder;
    return true;
}

// Whole paths: the running game has a working folder of its own. Each ends with a 0.
std::string message_of(const std::vector<fs::path>& opened) {
    std::string out;
    for (const fs::path& path : opened) {
        std::error_code error;
        const bool link = path.native().find("://") != std::string::npos;
        const fs::path whole = link ? path : fs::absolute(path, error);
        out += error ? path.native() : whole.native();
        out += '\0';
    }
    return out;
}

}  // namespace

Start take(const fs::path& folder, const std::vector<fs::path>& opened, std::chrono::milliseconds wait) {
    std::error_code error;
    fs::create_directories(folder, error);
    if (lock(folder)) return Start::kFirst;
    const fs::path ask = folder / kAskName;
    const std::string message = message_of(opened);
    const auto until = std::chrono::steady_clock::now() + wait;
    bool left = false;
    for (;;) {
        const bool there = fs::exists(ask, error);
        if (left && !there && !error) return Start::kHanded;
        if (!left && !there) left = io::write_file_atomically(ask, message);  // another start's goes first
        if (lock(folder)) {
            if (left) fs::remove(ask, error);  // this process opens it itself
            return Start::kFirst;
        }
        if (std::chrono::steady_clock::now() >= until) break;
        std::this_thread::sleep_for(kLook);
    }
    if (left && !fs::remove(ask, error) && !error) return Start::kHanded;  // taken in the last moment
    return Start::kNotTaken;
}

std::optional<std::vector<fs::path>> asked() {
    if (g_lock < 0) return std::nullopt;
    const fs::path ask = g_folder / kAskName;
    std::error_code error;
    if (!fs::exists(ask, error)) return std::nullopt;
    std::string message;
    if (io::read_file(ask, message) != io::ReadResult::Found) return std::nullopt;
    if (!fs::remove(ask, error)) return std::nullopt;  // its start gave up: it said so
    std::vector<fs::path> opened;
    for (std::size_t at = 0; at < message.size();) {
        const std::size_t end = message.find('\0', at);
        if (end == std::string::npos) break;
        if (end != at) opened.emplace_back(message.substr(at, end - at));
        at = end + 1u;
    }
    return opened;
}

}  // namespace galaxy::one_game
