// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// achievement_hook.h: the achievements' event stream.
#include "galaxy/achievement_hook.h"

#include "galaxy/achievements.h"
#include "galaxy/path_text.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace galaxy::achievement_hook {
namespace {

// A held event is asked about again this often.
constexpr std::chrono::milliseconds kHoldRecheck{100};
// The longest a connection or one line's write may take: a listener that stopped reading loses the line (the state file
// has the whole picture) and the connection, and never holds the hook's thread, nor so the game's end (INST-03).
constexpr int kSendWaitMs = 250;

#if defined(_WIN32)
// Set while the hook stops: a pipe write waiting for its reader ends at once.
HANDLE stop_event() {
    static const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return event;
}
#endif

void put_json_string(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20u) {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", byte);
            out += escaped;
        } else {
            out += c;
        }
    }
    out += '"';
}

bool all_digits(std::string_view text) {
    if (text.empty() || text.size() > 5u) return false;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

// Where the lines go. Every call is on the hook's thread.
class Link {
public:
    explicit Link(Target target) : target_(std::move(target)) {}
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;
    ~Link() {
        close();
#if defined(_WIN32)
        if (io_event_ != nullptr) CloseHandle(io_event_);
#endif
    }

    [[nodiscard]] bool connected() const {
        switch (target_.transport) {
        case Transport::Jsonl: return file_.is_open();
#if defined(_WIN32)
        case Transport::Pipe: return pipe_ != INVALID_HANDLE_VALUE;
        case Transport::Socket: return socket_ != INVALID_SOCKET;
#else
        case Transport::Pipe:
        case Transport::Socket: return fd_ >= 0;
#endif
        }
        return false;
    }

    // Opens the file, the pipe or the connection; false when the listener is not there (nothing waits for it).
    bool connect() {
        close();
        switch (target_.transport) {
        case Transport::Jsonl:
            // The file's name is UTF-8 (an account named in Japanese, Korean or with an emoji): a path from it, not the
            // system's code page.
            file_.open(galaxy::text_path(target_.where), std::ios::binary | std::ios::app);
            return file_.is_open();
        case Transport::Pipe: return open_pipe();
        case Transport::Socket: return open_socket();
        }
        return false;
    }

    bool write(const std::string& line) {
        if (target_.transport == Transport::Jsonl) {
            file_.write(line.data(), static_cast<std::streamsize>(line.size()));
            file_.flush();
            return static_cast<bool>(file_);
        }
        std::size_t done = 0u;
        while (done < line.size()) {
            const std::size_t left = line.size() - done;
#if defined(_WIN32)
            if (target_.transport == Transport::Pipe) {
                DWORD wrote = 0;
                if (!write_pipe(line.data() + done, static_cast<DWORD>(left), wrote)) return false;
                done += wrote;
            } else {
                const int sent = ::send(socket_, line.data() + done, static_cast<int>(left), 0);
                if (sent <= 0) return false;
                done += static_cast<std::size_t>(sent);
            }
#else
            int flags = 0;
#if defined(MSG_NOSIGNAL)
            if (target_.transport == Transport::Socket) flags = MSG_NOSIGNAL;
#endif
            const ssize_t sent = target_.transport == Transport::Socket ? ::send(fd_, line.data() + done, left, flags)
                                                                        : ::write(fd_, line.data() + done, left);
            if (sent < 0 && errno == EINTR) continue;
            if (sent <= 0) return false;  // EAGAIN (a full pipe), EPIPE (the reader left): this line is dropped
            done += static_cast<std::size_t>(sent);
#endif
        }
        return true;
    }

    void close() {
        if (file_.is_open()) file_.close();
#if defined(_WIN32)
        if (pipe_ != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
        }
        if (socket_ != INVALID_SOCKET) {
            closesocket(socket_);
            socket_ = INVALID_SOCKET;
        }
#else
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
#endif
    }

private:
#if defined(_WIN32)
    // One write to the pipe, waited for at most kSendWaitMs and never past the hook's stop: a reader that stopped reading
    // keeps a write to a full pipe waiting, which is cancelled. False: the line is dropped.
    bool write_pipe(const char* data, DWORD size, DWORD& wrote) {
        wrote = 0;
        if (io_event_ == nullptr) io_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (io_event_ == nullptr) return false;
        ResetEvent(io_event_);
        OVERLAPPED overlapped{};
        overlapped.hEvent = io_event_;
        if (!WriteFile(pipe_, data, size, nullptr, &overlapped) && GetLastError() != ERROR_IO_PENDING) return false;
        const HANDLE waits[2] = {io_event_, stop_event()};
        if (WaitForMultipleObjects(2, waits, FALSE, static_cast<DWORD>(kSendWaitMs)) != WAIT_OBJECT_0) {
            CancelIoEx(pipe_, &overlapped);
            (void)GetOverlappedResult(pipe_, &overlapped, &wrote, TRUE);  // the cancel's end: the buffer is ours again
            return false;
        }
        return GetOverlappedResult(pipe_, &overlapped, &wrote, FALSE) && wrote != 0;
    }
#endif

    bool open_pipe() {
#if defined(_WIN32)
        const std::string name = "\\\\.\\pipe\\" + target_.where;
        const int wide_size = MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, nullptr, 0);
        if (wide_size <= 0) return false;
        std::wstring wide(static_cast<std::size_t>(wide_size), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, wide.data(), wide_size);
        // No listener (no pipe of that name, or every instance busy): nothing is waited for.
        // Overlapped, so a write is waited for with a limit (write_pipe).
        pipe_ = CreateFileW(wide.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        return pipe_ != INVALID_HANDLE_VALUE;
#else
        // A named pipe with no reader refuses a non-blocking open (ENXIO): nothing is waited for.
        fd_ = ::open(target_.where.c_str(), O_WRONLY | O_NONBLOCK);
        if (fd_ >= 0) (void)fcntl(fd_, F_SETFD, FD_CLOEXEC);
        return fd_ >= 0;
#endif
    }

    bool open_socket() {
#if defined(_WIN32)
        static const bool started = [] {
            WSADATA data{};
            return WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        if (!started) return false;
        socket_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket_ == INVALID_SOCKET) return false;
#else
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd_ < 0) return false;
        (void)fcntl(fd_, F_SETFD, FD_CLOEXEC);
#if defined(SO_NOSIGPIPE)
        const int on = 1;
        (void)setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
#endif
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(target_.port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        // The connection is waited for at most kSendWaitMs (a listener that never accepts), and each send at most as long.
#if defined(_WIN32)
        u_long nonblocking = 1u;
        bool made = ioctlsocket(socket_, FIONBIO, &nonblocking) == 0;
        if (made && ::connect(socket_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            made = WSAGetLastError() == WSAEWOULDBLOCK;
            if (made) {
                fd_set writable, failed;
                FD_ZERO(&writable);
                FD_ZERO(&failed);
                FD_SET(socket_, &writable);
                FD_SET(socket_, &failed);
                timeval wait{0, kSendWaitMs * 1000};
                int error = 0;
                int size = sizeof(error);
                made = ::select(0, nullptr, &writable, &failed, &wait) == 1 && FD_ISSET(socket_, &writable) &&
                       getsockopt(socket_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) == 0 && error == 0;
            }
        }
        nonblocking = 0u;
        const DWORD send_wait = static_cast<DWORD>(kSendWaitMs);
        made = made && ioctlsocket(socket_, FIONBIO, &nonblocking) == 0 &&
               setsockopt(socket_, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&send_wait), sizeof(send_wait)) == 0;
#else
        const int flags = fcntl(fd_, F_GETFL, 0);
        bool made = flags >= 0 && fcntl(fd_, F_SETFL, flags | O_NONBLOCK) == 0;
        if (made && ::connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            made = errno == EINPROGRESS;
            if (made) {
                pollfd wait{fd_, POLLOUT, 0};
                int polled = 0;
                do {
                    polled = ::poll(&wait, 1, kSendWaitMs);
                } while (polled < 0 && errno == EINTR);
                int error = 0;
                socklen_t size = sizeof(error);
                made = polled == 1 && (wait.revents & POLLOUT) != 0 && getsockopt(fd_, SOL_SOCKET, SO_ERROR, &error, &size) == 0 &&
                       error == 0;
            }
        }
        const timeval send_wait{0, kSendWaitMs * 1000};
        made = made && fcntl(fd_, F_SETFL, flags) == 0 &&
               setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &send_wait, sizeof(send_wait)) == 0;
#endif
        if (!made) {
            close();
            return false;
        }
        return true;
    }

    Target target_;
    std::ofstream file_;
#if defined(_WIN32)
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE io_event_ = nullptr;
    SOCKET socket_ = INVALID_SOCKET;
#else
    int fd_ = -1;
#endif
};

struct Event {
    bool catalog = false;
    std::string line;  // an unlocked event's (a catalog's is made as it is sent)
};

// Never destroyed: the hook's thread may still wait on it while the process ends.
struct State {
    std::mutex mutex;
    std::condition_variable wake;     // an event, or the stop
    std::condition_variable settled;  // the queue went empty, or an event is held
    std::deque<Event> queue;
    std::unique_ptr<Link> link;
    std::thread thread;
    bool running = false;
    bool stop = false;
    bool ended = true;     // the thread has returned (shutdown waits for it with a limit)
    std::condition_variable gone;
    bool sending = false;  // an event taken from the queue and not yet sent
    bool holding = false;  // the first event waits for the HDR calibration
    bool down_logged = false;
    std::uint64_t overflowed = 0u;
    ExtensionSink sink;
};

State& state() {
    static State* s = new State;
    return *s;
}

std::atomic<Quiet (*)()> g_quiet{nullptr};

// Sends one line to the target; a new connection gets the catalog first.
void deliver(State& s, const std::string& line, bool is_catalog) {
    Link* const link = s.link.get();
    if (link == nullptr) return;
    if (!link->connected()) {
        if (!link->connect()) {
            if (!s.down_logged) {
                s.down_logged = true;
                std::cerr << "[achievements] hook: no listener; events are dropped until one is there\n";
            }
            return;
        }
        if (s.down_logged) {
            s.down_logged = false;
            std::cerr << "[achievements] hook: a listener is there\n";
        }
        if (!is_catalog && !link->write(catalog_event() + '\n')) {
            link->close();
            return;
        }
    }
    if (!link->write(line + '\n')) link->close();
}

void hook_loop();

void hook_main() {
    hook_loop();
    State& s = state();
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        s.ended = true;
    }
    s.gone.notify_all();
}

void hook_loop() {
#if !defined(_WIN32)
    // A reader that leaves makes a write raise SIGPIPE: blocked on this thread, so the write fails instead.
    sigset_t pipe_signal;
    sigemptyset(&pipe_signal);
    sigaddset(&pipe_signal, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_signal, nullptr);
#endif
    State& s = state();
    for (;;) {
        Event event;
        {
            std::unique_lock<std::mutex> lock(s.mutex);
            s.wake.wait(lock, [&s] { return s.stop || !s.queue.empty(); });
            if (s.stop) return;
        }
        const auto ask = g_quiet.load(std::memory_order_acquire);
        const Quiet now = ask != nullptr ? ask() : Quiet::No;
        {
            std::unique_lock<std::mutex> lock(s.mutex);
            if (now == Quiet::Hold) {
                s.holding = true;
                s.settled.notify_all();
                s.wake.wait_for(lock, kHoldRecheck, [&s] { return s.stop; });
                continue;
            }
            s.holding = false;
            if (s.queue.empty()) continue;
            event = std::move(s.queue.front());
            s.queue.pop_front();
            s.sending = now == Quiet::No;
        }
        if (now == Quiet::No) {
            const std::string line = event.catalog ? catalog_event() : std::move(event.line);
            const ExtensionSink sink = s.sink;
            if (event.catalog && sink.catalog != nullptr) sink.catalog(line.c_str());
            if (!event.catalog && sink.unlocked != nullptr) sink.unlocked(line.c_str());
            deliver(s, line, event.catalog);
        }
        {
            const std::lock_guard<std::mutex> lock(s.mutex);
            s.sending = false;
        }
        s.settled.notify_all();
    }
}

void enqueue(Event event) {
    State& s = state();
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.running) return;
        if (s.queue.size() >= kQueueMost) {
            s.queue.pop_front();
            if (s.overflowed++ == 0u) std::cerr << "[achievements] hook: the listener is behind; the oldest events are dropped\n";
        }
        s.queue.push_back(std::move(event));
    }
    s.wake.notify_all();
}

}  // namespace

std::optional<Target> parse(std::string_view spec, std::string& error) {
    Target target;
    if (spec.starts_with("jsonl:")) {
        target.transport = Transport::Jsonl;
        target.where = std::string(spec.substr(6u));
        if (target.where.empty()) {
            error = "jsonl: names no file";
            return std::nullopt;
        }
        return target;
    }
    if (spec.starts_with("pipe:")) {
        target.transport = Transport::Pipe;
        target.where = std::string(spec.substr(5u));
#if defined(_WIN32)
        if (target.where.empty() || target.where.size() > 200u || target.where.find_first_of("\\/") != std::string::npos) {
            error = "pipe: takes a pipe's name, without \\\\.\\pipe\\";
            return std::nullopt;
        }
#else
        if (target.where.empty()) {
            error = "pipe: names no named pipe";
            return std::nullopt;
        }
#endif
        return target;
    }
    if (spec.starts_with("socket:")) {
        std::string_view rest = spec.substr(7u);
        for (const std::string_view host : {std::string_view("127.0.0.1:"), std::string_view("localhost:")}) {
            if (rest.starts_with(host)) {
                rest.remove_prefix(host.size());
                break;
            }
        }
        unsigned long port = 0u;
        if (all_digits(rest)) port = std::stoul(std::string(rest));
        if (port == 0u || port > 65535u) {
            error = "socket: takes a port on this machine (socket:<port> or socket:127.0.0.1:<port>)";
            return std::nullopt;
        }
        target.transport = Transport::Socket;
        target.port = static_cast<std::uint16_t>(port);
        return target;
    }
    error = "not jsonl:, pipe: or socket:";
    return std::nullopt;
}

void set_quiet(Quiet (*quiet)()) noexcept {
    g_quiet.store(quiet, std::memory_order_release);
}

void set_extension_sink(const ExtensionSink& sink) noexcept {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.sink = sink;
}

bool start(const std::optional<Target>& target) {
    State& s = state();
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (s.running) return true;
        if (!target && s.sink.unlocked == nullptr && s.sink.catalog == nullptr) return false;
        s.link = target ? std::make_unique<Link>(*target) : nullptr;
        s.stop = false;
        s.running = true;
        s.ended = false;
        s.down_logged = false;
#if defined(_WIN32)
        ResetEvent(stop_event());
#endif
        s.thread = std::thread(hook_main);
    }
    enqueue(Event{true, {}});
    return true;
}

void unlocked(std::string_view id, std::string_view when) {
    {
        State& s = state();
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.running) return;
    }
    enqueue(Event{false, unlocked_event(id, when)});
}

std::string unlocked_event(std::string_view id, std::string_view when) {
    const achievements::Info* info = achievements::find(id);
    const bool mod = id.starts_with("mod:");
    const auto [unlocked_count, total] = achievements::counts();
    std::string out = "{\"schema\":" + std::to_string(kSchema) + ",\"event\":\"unlocked\",\"id\":";
    put_json_string(out, id);
    out += ",\"group\":";
    put_json_string(out, info != nullptr ? achievements::group_name(info->group) : "mod");
    out += ",\"name\":";
    if (info != nullptr) {
        put_json_string(out, info->name);
    } else {
        out += "null";
    }
    out += mod ? ",\"mod\":true,\"time\":" : ",\"mod\":false,\"time\":";
    put_json_string(out, when);
    out += ",\"unlocked\":" + std::to_string(unlocked_count) + ",\"total\":" + std::to_string(total) + "}";
    return out;
}

std::string catalog_event() {
    const std::string state = achievements::state_json(true);
    const std::string head = "{\"schema\":" + std::to_string(achievements::kStateSchema) + ",";
    if (!state.starts_with(head)) return state;
    return head + "\"event\":\"catalog\"," + state.substr(head.size());
}

bool shutdown(std::chrono::milliseconds limit) {
    State& s = state();
    std::thread thread;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.running && !s.thread.joinable()) return true;
        s.stop = true;
        s.running = false;
        s.queue.clear();
        thread = std::move(s.thread);
    }
#if defined(_WIN32)
    SetEvent(stop_event());
#endif
    s.wake.notify_all();
    bool ended = false;
    {
        std::unique_lock<std::mutex> lock(s.mutex);
        ended = s.gone.wait_for(lock, limit, [&s] { return s.ended; });
    }
    if (ended) {
        if (thread.joinable()) thread.join();
    } else if (thread.joinable()) {
        // Its write ends within kSendWaitMs and touches only the state, which is never destroyed.
        thread.detach();
    }
    return ended;
}

bool drain_for_tests(std::chrono::milliseconds limit) {
    State& s = state();
    std::unique_lock<std::mutex> lock(s.mutex);
    // A hold counts only while the quiet check still says Hold: the thread notices a lifted hold at its next recheck.
    return s.settled.wait_for(lock, limit, [&s] {
        const auto ask = g_quiet.load(std::memory_order_acquire);
        const bool hold = ask != nullptr && ask() == Quiet::Hold;
        return (s.queue.empty() && !s.sending) || (s.holding && hold);
    });
}

void stop_for_tests() {
    State& s = state();
    std::thread thread;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        s.stop = true;
        s.running = false;
        thread = std::move(s.thread);
    }
#if defined(_WIN32)
    SetEvent(stop_event());
#endif
    s.wake.notify_all();
    if (thread.joinable()) thread.join();
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.queue.clear();
    s.link.reset();
    s.sink = {};
    s.sending = false;
    s.holding = false;
    s.stop = false;
    g_quiet.store(nullptr, std::memory_order_release);
}

}  // namespace galaxy::achievement_hook
