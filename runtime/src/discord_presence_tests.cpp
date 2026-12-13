// Discord Rich Presence: the IPC frames and JSON the worker sends (galaxy/discord_presence.h).
#include "galaxy/discord_presence.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#elif defined(__linux__) && !defined(__ANDROID__) || defined(__APPLE__)
#define NEBULA_TEST_SOCKET 1
#include <cstdlib>
#include <filesystem>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

#if defined(_WIN32) || defined(NEBULA_TEST_SOCKET)
// A stand-in for Discord's end of the IPC: accepts one connection, answers the handshake with READY (unless `silent`),
// and records every frame until the worker closes its end.
class FakeDiscord {
public:
    struct Frame {
        unsigned opcode;
        std::string json;
    };
    FakeDiscord(std::string base, bool silent) : base_(std::move(base)), silent_(silent) {
#if defined(_WIN32)
        const std::string name = base_ + "0";
        pipe_ = CreateNamedPipeA(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536,
                                 65536, 0, nullptr);
        listening_ = pipe_ != INVALID_HANDLE_VALUE;
#else
        std::filesystem::create_directories(base_);
        const std::string path = base_ + "/discord-ipc-0";
        ::unlink(path.c_str());
        listener_ = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", path.c_str());
        listening_ = listener_ >= 0 && bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
                     listen(listener_, 1) == 0;
#endif
        if (listening_) thread_ = std::thread([this] { serve(); });
    }
    ~FakeDiscord() {
        if (thread_.joinable()) thread_.join();
#if defined(_WIN32)
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
#else
        if (listener_ >= 0) ::close(listener_);
        std::error_code error;
        std::filesystem::remove_all(base_, error);
#endif
    }
    bool listening() const { return listening_; }
    bool ended() const { return ended_.load(); }
    std::vector<Frame> frames() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return frames_;
    }
    // Waits (bounded) until a frame's JSON holds `text`.
    bool wait_for(const std::string& text, std::chrono::milliseconds limit) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < deadline) {
            for (const Frame& f : frames()) {
                if (f.json.find(text) != std::string::npos) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }
    bool connected() const { return connected_.load(); }

private:
    bool read_all(char* out, std::size_t size) {
        std::size_t got = 0;
        while (got < size) {
#if defined(_WIN32)
            DWORD n = 0;
            if (ReadFile(pipe_, out + got, static_cast<DWORD>(size - got), &n, nullptr) == FALSE || n == 0) return false;
#else
            const ssize_t n = ::read(client_, out + got, size - got);
            if (n <= 0) return false;
#endif
            got += static_cast<std::size_t>(n);
        }
        return true;
    }
    void send_all(const std::string& bytes) {
#if defined(_WIN32)
        DWORD n = 0;
        (void)WriteFile(pipe_, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr);
#else
        (void)::write(client_, bytes.data(), bytes.size());
#endif
    }
    void serve() {
#if defined(_WIN32)
        if (ConnectNamedPipe(pipe_, nullptr) == FALSE && GetLastError() != ERROR_PIPE_CONNECTED) {
            ended_ = true;
            return;
        }
#else
        client_ = accept(listener_, nullptr, nullptr);
        if (client_ < 0) {
            ended_ = true;
            return;
        }
#endif
        connected_ = true;
        for (;;) {
            char header[8];
            if (!read_all(header, 8u)) break;
            unsigned opcode = 0, length = 0;
            for (unsigned i = 0; i < 4u; ++i) {
                opcode |= static_cast<unsigned>(static_cast<unsigned char>(header[i])) << (8u * i);
                length |= static_cast<unsigned>(static_cast<unsigned char>(header[4u + i])) << (8u * i);
            }
            std::string json(length, '\0');
            if (length != 0u && !read_all(json.data(), length)) break;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                frames_.push_back({opcode, json});
            }
            if (opcode == 0u && !silent_) {
                send_all(galaxy::discord::frame(1u, "{\"cmd\":\"DISPATCH\",\"evt\":\"READY\"}"));
            }
        }
#if defined(_WIN32)
        (void)DisconnectNamedPipe(pipe_);
#else
        ::close(client_);
#endif
        ended_ = true;
    }

    std::string base_;
    bool silent_;
    bool listening_ = false;
#if defined(_WIN32)
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
#else
    int listener_ = -1;
    int client_ = -1;
#endif
    std::thread thread_;
    std::mutex mutex_;
    std::vector<Frame> frames_;
    std::atomic<bool> ended_{false};
    std::atomic<bool> connected_{false};
};

std::string test_base(const char* what) {
#if defined(_WIN32)
    return std::string("\\\\.\\pipe\\nebula-discord-test-") + what + "-" + std::to_string(GetCurrentProcessId()) + "-";
#else
    const char* tmp = std::getenv("TMPDIR");
    std::string root = tmp != nullptr && tmp[0] != 0 ? tmp : "/tmp";
    return root + "/nebula-discord-test-" + what + "-" + std::to_string(getpid());
#endif
}

// RC9: the worker is stopped from the shutdown: it clears the status (a null activity) and closes the pipe before it is
// joined, well inside the bound.
void stop_clears_and_joins() {
    using namespace galaxy::discord;
    FakeDiscord discord(test_base("stop"), false);
    expect(discord.listening(), "RC9: the stand-in Discord listens");
    detail::set_pipe_for_tests(test_base("stop"));
    set_activity(Activity{"Good Egg Galaxy", "Dino Piranha"});
    start("123");
    expect(discord.wait_for("Good Egg Galaxy", std::chrono::seconds(5)), "RC9: the status is shown");
    const auto before = std::chrono::steady_clock::now();
    const bool stopped = stop(std::chrono::milliseconds(2500));
    const auto took = std::chrono::steady_clock::now() - before;
    expect(stopped, "RC9: the worker ends within the bound and is joined");
    expect(took < std::chrono::milliseconds(2500), "RC9: inside 2.5 s");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!discord.ended() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    expect(discord.ended(), "RC9: the pipe is closed at the stop");
    const std::vector<FakeDiscord::Frame> frames = discord.frames();
    bool cleared = false, closed_after = false;
    for (const FakeDiscord::Frame& f : frames) {
        if (f.opcode == 1u && f.json.find("\"activity\":null") != std::string::npos) cleared = true;
        if (f.opcode == 2u && cleared) closed_after = true;
    }
    expect(cleared, "RC9: the status is cleared before the exit");
    expect(closed_after, "RC9: and the close frame follows the clear");
}

// Planted: Discord takes the connection and never answers the handshake (a hung Discord). The stop does not wait out
// the handshake's 3 s: the worker ends promptly and is joined.
void stop_during_handshake() {
    using namespace galaxy::discord;
    FakeDiscord discord(test_base("silent"), true);
    expect(discord.listening(), "RC9: the silent stand-in listens");
    detail::set_pipe_for_tests(test_base("silent"));
    start("123");
    const auto connect_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!discord.connected() && std::chrono::steady_clock::now() < connect_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(discord.wait_for("client_id", std::chrono::seconds(5)), "RC9: the handshake was sent");
    const auto before = std::chrono::steady_clock::now();
    const bool stopped = stop(std::chrono::milliseconds(2500));
    const auto took = std::chrono::steady_clock::now() - before;
    expect(stopped, "RC9: a stop during an unanswered handshake joins");
    expect(took < std::chrono::milliseconds(1000), "RC9: without waiting out the handshake (under 1 s)");
    bool cleared = false;
    for (const FakeDiscord::Frame& f : discord.frames()) {
        if (f.json.find("SET_ACTIVITY") != std::string::npos) cleared = true;
    }
    expect(!cleared, "RC9: nothing was shown, so nothing is sent but the close");
    detail::set_pipe_for_tests({});
}
#endif

}  // namespace

int main() {
    using namespace galaxy::discord;
    // Frame: opcode and length little-endian, then the JSON.
    const std::string f = frame(1u, "{}");
    expect(f.size() == 10u, "frame size");
    expect(f[0] == 1 && f[1] == 0 && f[2] == 0 && f[3] == 0, "frame opcode");
    expect(f[4] == 2 && f[5] == 0 && f[6] == 0 && f[7] == 0, "frame length");
    expect(f.substr(8) == "{}", "frame body");

    expect(handshake_json("123") == "{\"v\":1,\"client_id\":\"123\"}", "handshake");

    // Escaping: quotes, backslashes, control characters; UTF-8 (the game's accented names) passes through.
    expect(json_string("a\"b\\c\n") == "\"a\\\"b\\\\c\\n\"", "escape");
    expect(json_string("\x01") == "\"\\u0001\"", "control escape");
    expect(json_string("Galaxie \xC3\xA9toil\xC3\xA9" "e") == "\"Galaxie \xC3\xA9toil\xC3\xA9" "e\"", "utf-8 kept");

    const Activity activity{"Good Egg Galaxy", "Dino Piranha"};
    const std::string set = set_activity_json(42u, activity, 1000, 7u, false);
    expect(set.find("\"cmd\":\"SET_ACTIVITY\"") != std::string::npos, "cmd");
    expect(set.find("\"pid\":42") != std::string::npos, "pid");
    expect(set.find("\"details\":\"Good Egg Galaxy\"") != std::string::npos, "details");
    expect(set.find("\"state\":\"Dino Piranha\"") != std::string::npos, "state");
    expect(set.find("\"start\":1000") != std::string::npos, "timestamp");
    expect(set.find("\"nonce\":\"7\"") != std::string::npos, "nonce");

    // An empty line is left out; clearing sends a null activity.
    const std::string menu = set_activity_json(1u, Activity{"Choosing a file", ""}, 5, 1u, false);
    expect(menu.find("\"state\"") == std::string::npos, "empty state omitted");
    expect(set_activity_json(1u, {}, 0, 2u, true).find("\"activity\":null") != std::string::npos, "clear");

#if defined(_WIN32) || defined(NEBULA_TEST_SOCKET)
    stop_clears_and_joins();
    stop_during_handshake();
#endif
    // A stop with nothing started is done at once.
    expect(stop(std::chrono::milliseconds(10)), "stop without a worker");

    if (s_failures == 0) std::printf("discord presence: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
