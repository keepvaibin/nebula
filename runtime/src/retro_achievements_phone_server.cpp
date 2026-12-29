// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The phone page's listener (retro_achievements_phone.h): open only while its screen is, one connection at a time.
#include "retro_achievements_phone.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <cstdio>
#endif

#include <atomic>
#include <chrono>
#include <mutex>
#include <cstdio>
#include <thread>

namespace galaxy::retro {
namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNone = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
bool sockets_ready() {
    static const bool ready = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ready;
}
#else
using Socket = int;
constexpr Socket kNone = -1;
void close_socket(Socket s) { ::close(s); }
bool sockets_ready() { return true; }
#endif

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// The address the computer reaches the local network with: what a datagram socket would send from (nothing is sent).
std::uint32_t local_address() {
    const Socket s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kNone) return 0u;
    std::uint32_t out = 0u;
    for (const std::uint32_t distant : {0xc0a80001u, 0x0a000001u, 0xac100001u}) {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(9);
        to.sin_addr.s_addr = htonl(distant);
        sockaddr_in from{};
        socklen_t length = sizeof(from);
        if (::connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0 &&
            ::getsockname(s, reinterpret_cast<sockaddr*>(&from), &length) == 0) {
            const std::uint32_t address = ntohl(from.sin_addr.s_addr);
            if (PhoneSignIn::private_peer(address) && (address >> 24) != 127u) {
                out = address;
                break;
            }
        }
    }
    close_socket(s);
    return out;
}

bool readable(Socket s, int milliseconds) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval wait{milliseconds / 1000, (milliseconds % 1000) * 1000};
    return ::select(static_cast<int>(s) + 1, &set, nullptr, nullptr, &wait) > 0;
}

}  // namespace

bool random_bytes(void* out, std::size_t size) {
#if defined(_WIN32)
    return BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
#else
    std::FILE* file = std::fopen("/dev/urandom", "rb");
    if (file == nullptr) return false;
    const bool read = std::fread(out, 1, size, file) == size;
    std::fclose(file);
    return read;
#endif
}

struct PhoneServer::State {
    std::thread thread;
    std::atomic<bool> quit{false};
    std::atomic<bool> open{false};
    std::mutex mutex;  // over `page`
    std::unique_ptr<PhoneSignIn> page;
    std::string url;
    Socket listener = kNone;

    void serve() {
        for (;;) {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                if (quit.load() || page->over(now_ms())) break;
            }
            if (!readable(listener, 100)) continue;
            sockaddr_in from{};
            socklen_t length = sizeof(from);
            const Socket peer = ::accept(listener, reinterpret_cast<sockaddr*>(&from), &length);
            if (peer == kNone) continue;
#if defined(SO_NOSIGPIPE)
            const int quiet = 1;
            ::setsockopt(peer, SOL_SOCKET, SO_NOSIGPIPE, &quiet, sizeof(quiet));
#endif
            std::string received;
            std::size_t whole = 0u;
            const std::uint64_t until = now_ms() + 2000u;  // a sender that dawdles does not hold the page
            while (!quit.load() && now_ms() < until && (whole = PhoneSignIn::complete(received)) == 0u) {
                if (!readable(peer, 100)) continue;
                char bytes[1024];
                const auto got = ::recv(peer, bytes, sizeof(bytes), 0);
                if (got <= 0) break;
                received.append(bytes, static_cast<std::size_t>(got));
            }
            if (whole != 0u && whole != std::string_view::npos) {
                std::string out;
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    out = page->handle(ntohl(from.sin_addr.s_addr), std::string_view(received).substr(0, whole), now_ms());
                }
                for (std::size_t sent = 0u; sent < out.size();) {
#if defined(MSG_NOSIGNAL)
                    constexpr int kFlags = MSG_NOSIGNAL;
#else
                    constexpr int kFlags = 0;
#endif
                    const auto put = ::send(peer, out.data() + sent, static_cast<int>(out.size() - sent), kFlags);
                    if (put <= 0) break;
                    sent += static_cast<std::size_t>(put);
                }
            }
            wipe(received);
            close_socket(peer);
        }
        close_socket(listener);
        listener = kNone;
        open.store(false);
    }
};

PhoneServer::PhoneServer() : state_(std::make_unique<State>()) {}
PhoneServer::~PhoneServer() { stop(); }

bool PhoneServer::start(const PhoneTexts& texts, bool loopback) {
    stop();
    if (!sockets_ready()) return false;
    const std::uint32_t address = loopback ? 0x7f000001u : local_address();
    Key key;
    if (address == 0u || !random_bytes(key.data(), key.size())) return false;
    const Socket listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listener == kNone) return false;
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(address);  // this network's address alone, never every one
    socklen_t length = sizeof(at);
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&at), sizeof(at)) != 0 || ::listen(listener, 4) != 0 ||
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&at), &length) != 0) {
        close_socket(listener);
        return false;
    }
    char dotted[24];
    std::snprintf(dotted, sizeof(dotted), "%u.%u.%u.%u", address >> 24, (address >> 16) & 255u, (address >> 8) & 255u,
                  address & 255u);
    state_->page = std::make_unique<PhoneSignIn>(key, std::string(dotted) + ':' + std::to_string(ntohs(at.sin_port)), texts,
                                                 now_ms());
    key.fill(0u);
    state_->url = state_->page->url();
    state_->listener = listener;
    state_->quit.store(false);
    state_->open.store(true);
    state_->thread = std::thread([this] { state_->serve(); });
    return true;
}

void PhoneServer::stop() {
    state_->quit.store(true);
    if (state_->thread.joinable()) state_->thread.join();
    state_->page.reset();
    state_->url.clear();
}

std::string PhoneServer::url() const { return state_->url; }
bool PhoneServer::open() const { return state_->open.load(); }

std::optional<PhoneSignInResult> PhoneServer::take() {
    const std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->page == nullptr) return std::nullopt;
    return state_->page->take();
}

}  // namespace galaxy::retro
