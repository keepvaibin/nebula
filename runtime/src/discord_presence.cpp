#include "galaxy/discord_presence.h"

#include "galaxy/strict_json.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
// Discord on a Mac listens on a Unix socket in the user's temporary folder (discord-ipc-0 to 9), with the same frames as
// Windows' pipe.
#define NEBULA_DISCORD_SOCKET 1
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#elif defined(__linux__) && !defined(__ANDROID__)
// Discord on Linux listens on a Unix socket in XDG_RUNTIME_DIR (discord-ipc-0 to 9), the Flatpak and Snap builds in
// their own folders under it, with the same frames as Windows' pipe.
#define NEBULA_DISCORD_SOCKET 1
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#if !defined(NEBULA_DISCORD_SOCKET)
#define NEBULA_DISCORD_SOCKET 0
#endif

namespace galaxy::discord {

namespace {
// Discord's IPC opcodes.
constexpr std::uint32_t kOpHandshake = 0u;
constexpr std::uint32_t kOpFrame = 1u;
constexpr std::uint32_t kOpClose = 2u;
constexpr std::uint32_t kOpPing = 3u;
constexpr std::uint32_t kOpPong = 4u;
// Discord takes 5 SET_ACTIVITY in 20 s.
constexpr std::size_t kUpdatesMost = 5u;
constexpr std::int64_t kUpdatesTimeMs = 20000;
std::atomic<std::int64_t> g_updates_time_ms{kUpdatesTimeMs};

// RC9: never destroyed, so the worker never meets a destroyed mutex or activity while the process ends; it is joined
// from the shutdown (stop) after it has cleared the status and closed the pipe.
struct Shared {
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable ended_wake;
    std::string client_id;
    Activity activity;
    Activity override_activity;
    bool overridden = false;
    std::deque<std::pair<std::string, bool>> replies;  // join requests answered: user id, accepted
    std::atomic<std::uint32_t> state{0u};
    // The listener, under a mutex of its own: held while it runs, so listen(nullptr) returns after the last call.
    std::mutex listener_mutex;
    void (*listener)(void*, const Event&) = nullptr;
    void* listener_user = nullptr;
    std::atomic<bool> listening{false};
    bool (*enabled_provider)() = nullptr;
    bool dirty = true;
    bool started = false;
    bool stopping = false;
    bool ended = false;
    std::thread thread;
    // Tests: where the worker looks for Discord in place of its own pipe or socket names.
    std::string pipe_for_tests;
    // The folders a socket may be in (Pipe::open), read at start on the caller's thread: getenv on the worker would race
    // a setenv of another thread (the Vulkan start's, vk_context.cpp), which glibc does not make safe.
    std::vector<std::string> folders;
};

Shared& shared() {
    static Shared* s = new Shared;
    return *s;
}
}  // namespace

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
                out += escaped;
            } else {
                out += ch;  // UTF-8 passes through
            }
        }
    }
    return out + "\"";
}

std::string frame(std::uint32_t opcode, std::string_view json) {
    std::string out(8u, '\0');
    const std::uint32_t length = static_cast<std::uint32_t>(json.size());
    for (unsigned i = 0; i < 4u; ++i) {
        out[i] = static_cast<char>((opcode >> (8u * i)) & 0xFFu);
        out[4u + i] = static_cast<char>((length >> (8u * i)) & 0xFFu);
    }
    out.append(json);
    return out;
}

std::string handshake_json(std::string_view client_id) {
    return "{\"v\":1,\"client_id\":" + json_string(client_id) + "}";
}

std::string set_activity_json(std::uint32_t pid, const Activity& activity, std::int64_t start_seconds,
                              std::uint32_t nonce, bool clear) {
    std::string json = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) + ",\"activity\":";
    if (clear) {
        json += "null";
    } else {
        json += "{";
        bool first = true;
        const auto field = [&](const char* name, const std::string& value) {
            if (value.empty()) return;
            json += first ? "" : ",";
            json += "\"" + std::string(name) + "\":" + json_string(value);
            first = false;
        };
        field("details", activity.details);
        field("state", activity.state);
        json += first ? "" : ",";
        json += "\"timestamps\":{\"start\":" +
                std::to_string(activity.start != 0 ? activity.start : start_seconds);
        if (activity.end != 0) json += ",\"end\":" + std::to_string(activity.end);
        json += "}";
        json += ",\"assets\":{\"large_image\":\"nebula\",\"large_text\":" +
                json_string(activity.large_text.empty() ? "Super Mario Galaxy (Nebula)" : activity.large_text);
        if (!activity.small_image.empty()) {
            json += ",\"small_image\":" + json_string(activity.small_image);
            if (!activity.small_text.empty()) json += ",\"small_text\":" + json_string(activity.small_text);
        }
        json += "}";
        if (!activity.party_id.empty()) {
            json += ",\"party\":{\"id\":" + json_string(activity.party_id);
            if (activity.party_max != 0u) {
                json += ",\"size\":[" + std::to_string(activity.party_size) + "," +
                        std::to_string(activity.party_max) + "]";
            }
            json += "}";
        }
        if (!activity.join_secret.empty()) json += ",\"secrets\":{\"join\":" + json_string(activity.join_secret) + "}";
        json += "}";
    }
    json += "},\"nonce\":\"" + std::to_string(nonce) + "\"}";
    return json;
}

bool read_event(std::string_view json, Event& out) {
    galaxy::json::Value root;
    if (json.size() > kFrameMost || !galaxy::json::parse_utf8(json, root)) return false;
    const auto text = [](const galaxy::json::Value* v) -> const std::string* {
        return v != nullptr && v->type == galaxy::json::Value::String ? &v->text : nullptr;
    };
    const std::string* const command = text(root.find("cmd"));
    const std::string* const event = text(root.find("evt"));
    const galaxy::json::Value* const data = root.find("data");
    if (command == nullptr || *command != "DISPATCH" || event == nullptr || data == nullptr) return false;
    // A secret or a name goes to the mod as a C text: none with a zero byte or a control character.
    const auto plain = [](const std::string& s, std::size_t most) {
        if (s.empty() || s.size() > most) return false;
        for (const char c : s) {
            if (static_cast<unsigned char>(c) < 0x20u || c == 0x7F) return false;
        }
        return true;
    };
    out = Event{};
    if (*event == "ACTIVITY_JOIN") {
        const std::string* const secret = text(data->find("secret"));
        if (secret == nullptr || !plain(*secret, kSecretMost)) return false;
        out.kind = Event::Join;
        out.secret = *secret;
        return true;
    }
    if (*event != "ACTIVITY_JOIN_REQUEST") return false;
    const galaxy::json::Value* const user = data->find("user");
    if (user == nullptr) return false;
    const std::string* const id = text(user->find("id"));
    const std::string* name = text(user->find("global_name"));
    if (name == nullptr || name->empty()) name = text(user->find("username"));
    if (id == nullptr || id->empty() || id->size() > 24u || id->find_first_not_of("0123456789") != std::string::npos ||
        name == nullptr || !plain(*name, 127u)) {
        return false;
    }
    out.kind = Event::JoinRequest;
    out.user_id = *id;
    out.user_name = *name;
    return true;
}

#if defined(_WIN32) || NEBULA_DISCORD_SOCKET
namespace {
#if defined(_WIN32)
std::uint32_t process_id() { return static_cast<std::uint32_t>(GetCurrentProcessId()); }

// The pipe is opened for overlapped I/O: a write or a read waits on an event with a time limit, not on a sleep.
class Pipe {
public:
    Pipe() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~Pipe() {
        close();
        if (event_ != nullptr) CloseHandle(event_);
    }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    bool open() {
        if (event_ == nullptr) return false;
        std::wstring prefix = L"\\\\.\\pipe\\discord-ipc-";
        {
            const std::lock_guard<std::mutex> lock(shared().mutex);
            if (!shared().pipe_for_tests.empty()) prefix.assign(shared().pipe_for_tests.begin(), shared().pipe_for_tests.end());
        }
        for (int i = 0; i < 10; ++i) {
            const std::wstring name = prefix + std::to_wstring(i);
            handle_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
                                  nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) return true;
        }
        handle_ = INVALID_HANDLE_VALUE;
        return false;
    }
    bool is_open() const { return handle_ != INVALID_HANDLE_VALUE; }
    void close() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
    bool write(const std::string& bytes) {
        OVERLAPPED overlapped{};
        overlapped.hEvent = event_;
        DWORD written = 0;
        if (WriteFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped) == FALSE) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (WaitForSingleObject(event_, 2000) != WAIT_OBJECT_0) {
                (void)CancelIoEx(handle_, &overlapped);
                (void)GetOverlappedResult(handle_, &overlapped, &written, TRUE);
                return false;
            }
        }
        return GetOverlappedResult(handle_, &overlapped, &written, FALSE) != FALSE && written == bytes.size();
    }
    // Waits up to `milliseconds` for Discord to send something and appends it to `out`; false when the pipe broke.
    bool read_wait(std::string* out, DWORD milliseconds) {
        char buffer[4096];
        OVERLAPPED overlapped{};
        overlapped.hEvent = event_;
        DWORD got = 0;
        if (ReadFile(handle_, buffer, sizeof(buffer), nullptr, &overlapped) == FALSE) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (WaitForSingleObject(event_, milliseconds) != WAIT_OBJECT_0) {
                // Nothing came in time: what arrived while the read was being cancelled still counts.
                (void)CancelIoEx(handle_, &overlapped);
                (void)GetOverlappedResult(handle_, &overlapped, &got, TRUE);
                if (got != 0 && out != nullptr) out->append(buffer, got);
                return true;
            }
        }
        if (GetOverlappedResult(handle_, &overlapped, &got, FALSE) == FALSE) return false;
        if (out != nullptr) out->append(buffer, got);
        return true;
    }
    // Reads whatever Discord has sent (its replies), without waiting; false when the pipe broke.
    bool drain(std::string* first_frame) {
        for (;;) {
            DWORD available = 0;
            if (PeekNamedPipe(handle_, nullptr, 0, nullptr, &available, nullptr) == FALSE) return false;
            if (available == 0) return true;
            if (!read_wait(first_frame, 1000)) return false;
        }
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;
};
#else
std::uint32_t process_id() { return static_cast<std::uint32_t>(getpid()); }

// Discord's socket, non-blocking once connected: a write or a read waits in poll() with a time limit, not on a sleep.
class Pipe {
public:
    Pipe() = default;
    ~Pipe() { close(); }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    bool open() {
        {
            std::string base;
            {
                const std::lock_guard<std::mutex> lock(shared().mutex);
                base = shared().pipe_for_tests;
            }
            if (!base.empty()) return connect_in(base) == Found::kYes;
        }
        // Where Discord makes it: the folder in TMPDIR on a Mac, XDG_RUNTIME_DIR on Linux (TMP and TEMP where those are
        // set), and on Linux the Flatpak and Snap builds' folders under it.
        std::vector<std::string> folders;
        {
            const std::lock_guard<std::mutex> lock(shared().mutex);
            folders = shared().folders;
        }
#if defined(__linux__)
        const char* const builds[] = {"", "/app/com.discordapp.Discord", "/snap.discord"};
#else
        const char* const builds[] = {""};
#endif
        for (const std::string& folder : folders) {
            if (folder.empty()) continue;
            std::string root = folder;
            while (root.size() > 1u && root.back() == '/') root.pop_back();
            for (const char* build : builds) {
                switch (connect_in(root + build)) {
                case Found::kYes: return true;
                case Found::kNoSocket: return false;
                case Found::kNo: break;
                }
            }
        }
        return false;
    }
    bool is_open() const { return fd_ >= 0; }
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    bool write(const std::string& bytes) {
        std::size_t sent = 0u;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (sent < bytes.size()) {
            const ssize_t n = ::send(fd_, bytes.data() + sent, bytes.size() - sent, kNoSignal);
            if (n > 0) {
                sent += static_cast<std::size_t>(n);
                continue;
            }
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0 || !wait(POLLOUT, static_cast<int>(left.count()))) return false;
        }
        return true;
    }
    // Waits up to `milliseconds` for Discord to send something and appends it to `out`; false when the socket broke.
    bool read_wait(std::string* out, unsigned milliseconds) {
        pollfd ready{fd_, POLLIN, 0};
        const int got = poll(&ready, 1, static_cast<int>(milliseconds));
        if (got < 0) return errno == EINTR;
        if (got == 0) return true;
        char buffer[4096];
        const ssize_t n = ::recv(fd_, buffer, sizeof(buffer), 0);
        if (n == 0) return false;  // Discord closed it
        if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        if (out != nullptr) out->append(buffer, static_cast<std::size_t>(n));
        return true;
    }
    // Reads whatever Discord has sent (its replies), without waiting; false when the socket broke.
    bool drain(std::string* first_frame) {
        for (;;) {
            pollfd ready{fd_, POLLIN, 0};
            const int got = poll(&ready, 1, 0);
            if (got < 0) return errno == EINTR;
            if (got == 0) return true;
            if (!read_wait(first_frame, 1000)) return false;
        }
    }

private:
    enum class Found { kYes, kNo, kNoSocket };
    // Connects to discord-ipc-0 to 9 in `base`. kNoSocket: the system made no socket at all.
    Found connect_in(const std::string& base) {
        for (int i = 0; i < 10; ++i) {
            const std::string path = base + "/discord-ipc-" + std::to_string(i);
            sockaddr_un address{};
            if (path.size() >= sizeof(address.sun_path)) continue;
            address.sun_family = AF_UNIX;
            std::memcpy(address.sun_path, path.c_str(), path.size() + 1u);
            const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd < 0) return Found::kNoSocket;
#if defined(SO_NOSIGPIPE)
            const int on = 1;
            (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));  // a closed socket is an error, not a signal
#endif
            if (connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
                fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) == 0) {
                fd_ = fd;
                return Found::kYes;
            }
            ::close(fd);
        }
        return Found::kNo;
    }
    bool wait(short events, int milliseconds) {
        pollfd ready{fd_, events, 0};
        const int got = poll(&ready, 1, milliseconds);
        return got > 0 && (ready.revents & (POLLERR | POLLHUP | POLLNVAL)) == 0;
    }
    // Linux has no SO_NOSIGPIPE: each send asks for an error rather than the signal.
#if defined(MSG_NOSIGNAL)
    static constexpr int kNoSignal = MSG_NOSIGNAL;
#else
    static constexpr int kNoSignal = 0;
#endif
    int fd_ = -1;
};
#endif

std::uint32_t little_endian(const std::string& bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4u; ++i) value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8u * i);
    return value;
}

// The whole frames at the front of `in`, taken out: a ping answered, events given to the listener. False: Discord
// closes, or a frame longer than any it sends.
bool take_frames(Pipe& pipe, std::string& in) {
    Shared& s = shared();
    while (in.size() >= 8u) {
        const std::uint32_t opcode = little_endian(in, 0u);
        const std::uint32_t length = little_endian(in, 4u);
        if (length > kFrameMost) return false;
        if (in.size() - 8u < length) break;
        const std::string_view body(in.data() + 8u, length);
        if (opcode == kOpClose) return false;
        if (opcode == kOpPing) {
            if (!pipe.write(frame(kOpPong, body))) return false;
        } else if (opcode == kOpFrame && s.listening.load()) {
            Event event;
            if (read_event(body, event)) {
                const std::lock_guard<std::mutex> lock(s.listener_mutex);
                if (s.listener != nullptr) s.listener(s.listener_user, event);
            }
        }
        in.erase(0u, 8u + length);
    }
    return in.size() <= kFrameMost + 8u;
}

void worker() {
    Shared& s = shared();
    Pipe pipe;
    std::string in;  // what Discord has sent and is not yet a whole frame
    bool subscribed = false;
    std::deque<std::chrono::steady_clock::time_point> updates;  // the SET_ACTIVITY of the last 20 s
    bool pending = false;  // a status still to send
    std::uint32_t nonce = 1u;
    const std::int64_t start = std::chrono::duration_cast<std::chrono::seconds>(
                                   std::chrono::system_clock::now().time_since_epoch()).count();
    auto next_attempt = std::chrono::steady_clock::now();
    bool shown = false;
    for (;;) {
        std::string client_id;
        Activity activity;
        bool enabled = false, dirty = false, stopping = false;
        std::deque<std::pair<std::string, bool>> replies;
        {
            std::unique_lock<std::mutex> lock(s.mutex);
            s.wake.wait_for(lock, std::chrono::seconds(1), [&s] { return s.dirty || s.stopping; });
            stopping = s.stopping;
            client_id = s.client_id;
            activity = s.overridden ? s.override_activity : s.activity;
            replies.swap(s.replies);
            // The provider reads the settings, which may be going away once stopping: not asked then.
            enabled = !stopping && (s.enabled_provider == nullptr || s.enabled_provider());
            dirty = s.dirty;
            s.dirty = false;
        }
        if (stopping) {
            // RC9: the game is ending. The status is cleared before the pipe closes (Discord would otherwise show it
            // until it notices the pipe gone), each write bounded by the pipe's 2 s.
            if (pipe.is_open()) {
                if (shown) (void)pipe.write(frame(kOpFrame, set_activity_json(process_id(), {}, start, nonce++, true)));
                (void)pipe.write(frame(kOpClose, "{}"));
                pipe.close();
                std::fprintf(stderr, "[discord] status cleared at exit\n");
            }
            break;
        }
        if (!enabled || client_id.empty()) {
            s.state.store(static_cast<std::uint32_t>(State::Off));
            if (pipe.is_open()) {
                // Leaving: Discord is told on a best effort, the pipe closes either way.
                if (shown) (void)pipe.write(frame(kOpFrame, set_activity_json(process_id(), {}, start, nonce++, true)));
                (void)pipe.write(frame(kOpClose, "{}"));
                pipe.close();
                std::fprintf(stderr, "[discord] status off\n");
            }
            shown = false;
            continue;
        }
        if (!pipe.is_open()) {
            s.state.store(static_cast<std::uint32_t>(State::Waiting));
            if (std::chrono::steady_clock::now() < next_attempt) continue;
            next_attempt = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            if (!pipe.open()) continue;
            std::string ready;
            bool ok = pipe.write(frame(kOpHandshake, handshake_json(client_id)));
            // Discord answers READY (or closes on an unknown application) within a moment.
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            const auto stop_asked = [&s] {
                const std::lock_guard<std::mutex> lock(s.mutex);
                return s.stopping;
            };
            while (ok && ready.size() < 8u && std::chrono::steady_clock::now() < deadline && !stop_asked()) {
                ok = pipe.read_wait(&ready, 300);
            }
            if (stop_asked()) {
                // The game is ending during the handshake: nothing was shown, so nothing to clear.
                (void)pipe.write(frame(kOpClose, "{}"));
                pipe.close();
                continue;  // the next turn sees stopping and ends
            }
            if (!ok || ready.size() < 8u || static_cast<unsigned char>(ready[0]) != kOpFrame) {
                std::fprintf(stderr, "[discord] no answer to the handshake; retrying in 15 s\n");
                pipe.close();
                continue;
            }
            std::fprintf(stderr, "[discord] connected\n");
            dirty = true;
            in = std::move(ready);  // the READY frame, and what may follow it
            subscribed = false;
        }
        s.state.store(static_cast<std::uint32_t>(State::Connected));
        bool ok = true;
        // Join events: asked for after READY, while a mod listens.
        if (const bool wanted = s.listening.load(); wanted != subscribed) {
            for (const char* event : {"ACTIVITY_JOIN", "ACTIVITY_JOIN_REQUEST"}) {
                ok = ok && pipe.write(frame(kOpFrame, std::string("{\"cmd\":\"") + (wanted ? "SUBSCRIBE" : "UNSUBSCRIBE") +
                                                          "\",\"evt\":\"" + event + "\",\"args\":{},\"nonce\":\"" +
                                                          std::to_string(nonce++) + "\"}"));
            }
            subscribed = wanted;
        }
        for (const auto& [user, accept] : replies) {
            ok = ok && pipe.write(frame(kOpFrame, std::string("{\"cmd\":\"") +
                                                      (accept ? "SEND_ACTIVITY_JOIN_INVITE" : "CLOSE_ACTIVITY_REQUEST") +
                                                      "\",\"args\":{\"user_id\":" + json_string(user) +
                                                      "},\"nonce\":\"" + std::to_string(nonce++) + "\"}"));
        }
        pending = pending || dirty;
        const auto now = std::chrono::steady_clock::now();
        const std::chrono::milliseconds updates_time(g_updates_time_ms.load());
        while (!updates.empty() && now - updates.front() >= updates_time) updates.pop_front();
        if (ok && pending && updates.size() < kUpdatesMost) {
            ok = pipe.write(frame(kOpFrame, set_activity_json(process_id(), activity, start, nonce++, false)));
            if (ok) {
                pending = false;
                updates.push_back(now);
                shown = true;
                std::fprintf(stderr, "[discord] status: %s | %s\n", activity.details.c_str(), activity.state.c_str());
            }
        }
        ok = ok && pipe.drain(&in) && take_frames(pipe, in);
        if (!ok) {
            pipe.close();
            shown = false;
            pending = false;
            std::lock_guard<std::mutex> lock(s.mutex);
            s.dirty = true;  // shown again once Discord is back
        }
    }
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        s.ended = true;
        s.state.store(static_cast<std::uint32_t>(State::Off));
    }
    s.ended_wake.notify_all();
}
}  // namespace
#endif

bool supported() noexcept {
#if defined(_WIN32) || NEBULA_DISCORD_SOCKET
    return true;
#else
    return false;
#endif
}

namespace {
// RC9: a process that ends without the host's own stop (a return from main, exit()) still clears the status: the
// worker is alive while exit() runs its handlers (threads end only after them), and this runs before the statics the
// handlers registered earlier are destroyed.
void stop_at_exit() {
    (void)stop(std::chrono::milliseconds(2500));
}
}  // namespace

void start(std::string client_id) {
    Shared& s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.started) return;
    static const bool registered = std::atexit(stop_at_exit) == 0;
    (void)registered;
    s.started = true;
    s.client_id = std::move(client_id);
    s.stopping = false;
    s.ended = false;
    s.dirty = true;
    s.folders.clear();
#if !defined(_WIN32)
    for (const char* name : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
        const char* const folder = std::getenv(name);
        s.folders.emplace_back(folder != nullptr ? folder : "");
    }
    s.folders.emplace_back("/tmp");
#endif
#if defined(_WIN32)
    if (s.client_id.empty()) return;
    s.thread = std::thread(worker);
    (void)SetThreadPriority(s.thread.native_handle(), THREAD_PRIORITY_BELOW_NORMAL);
#elif NEBULA_DISCORD_SOCKET
    if (s.client_id.empty()) return;
    s.thread = std::thread([] {
#if defined(__APPLE__)
        (void)pthread_setname_np("Nebula Discord");
        (void)pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);  // below the game's threads
#else
        (void)pthread_setname_np(pthread_self(), "nebula-discord");  // 15 characters at most
        (void)setpriority(PRIO_PROCESS, 0, 5);  // Linux: this thread only, below the game's threads
#endif
        worker();
    });
#endif
}

bool stop(std::chrono::milliseconds limit) {
    Shared& s = shared();
    std::unique_lock<std::mutex> lock(s.mutex);
    if (!s.started) return true;
    if (!s.thread.joinable()) {
        s.started = false;  // no worker (no client id, or a system without Discord's IPC)
        return true;
    }
    s.stopping = true;
    s.wake.notify_all();
    if (!s.ended_wake.wait_for(lock, limit, [&s] { return s.ended; })) {
        // Still in a write or the handshake past the limit: left to end by itself (the state is never destroyed).
        return false;
    }
    std::thread thread = std::move(s.thread);
    s.started = false;
    s.stopping = false;
    lock.unlock();
    thread.join();
    return true;
}

void set_enabled_provider(bool (*provider)()) {
    std::lock_guard<std::mutex> lock(shared().mutex);
    shared().enabled_provider = provider;
}

void set_activity(const Activity& activity) {
    Shared& s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.activity == activity) return;
    s.activity = activity;
    if (s.overridden) return;  // a mod's status is shown
    s.dirty = true;
    s.wake.notify_one();
}

void set_override(const Activity* activity) {
    Shared& s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (activity == nullptr ? !s.overridden : s.overridden && s.override_activity == *activity) return;
    s.overridden = activity != nullptr;
    s.override_activity = activity != nullptr ? *activity : Activity{};
    s.dirty = true;
    s.wake.notify_one();
}

void listen(void (*fn)(void* user, const Event& event), void* user) {
    Shared& s = shared();
    {
        const std::lock_guard<std::mutex> lock(s.listener_mutex);
        s.listener = fn;
        s.listener_user = user;
        s.listening.store(fn != nullptr);
    }
    s.wake.notify_one();
}

void reply(std::string user_id, bool accept) {
    Shared& s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.state.load() != static_cast<std::uint32_t>(State::Connected) || s.replies.size() >= 16u) return;
    s.replies.emplace_back(std::move(user_id), accept);
}

State state() noexcept { return static_cast<State>(shared().state.load()); }

namespace detail {
void set_updates_time_for_tests(std::int64_t milliseconds) { g_updates_time_ms.store(milliseconds); }
void set_pipe_for_tests(std::string name) {
    std::lock_guard<std::mutex> lock(shared().mutex);
    shared().pipe_for_tests = std::move(name);
}
}  // namespace detail

}  // namespace galaxy::discord
