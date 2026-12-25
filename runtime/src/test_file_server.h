// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// For the tests: a web server on 127.0.0.1 that holds one file, in place of the release a download reads. It answers a range as
// GitHub's storage does. Included before windows.h.
#pragma once

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace galaxy::test {

class FileServer {
public:
#if defined(_WIN32)
    using Socket = SOCKET;
    static constexpr Socket kNone = INVALID_SOCKET;
#else
    using Socket = int;
    static constexpr Socket kNone = -1;
#endif

    explicit FileServer(std::string bytes) : bytes_(std::move(bytes)) {
#if defined(_WIN32)
        WSADATA started{};
        (void)WSAStartup(MAKEWORD(2, 2), &started);
#endif
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(address);
        if (listener_ == kNone || ::bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
            ::listen(listener_, 16) != 0 || ::getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &size) != 0) {
            return;
        }
        port_ = ntohs(address.sin_port);
        thread_ = std::thread([this] { serve(); });
    }
    ~FileServer() { stop(); }
    FileServer(const FileServer&) = delete;
    FileServer& operator=(const FileServer&) = delete;

    // From here on nothing answers at url().
    void stop() {
        if (stopping_.exchange(true)) return;
        if (thread_.joinable()) {
            // A connection of its own ends the wait for the next one.
            const Socket last = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(port_);
            (void)::connect(last, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
            close_socket(last);
            thread_.join();
        }
        if (listener_ != kNone) close_socket(listener_);
    }

    [[nodiscard]] bool listening() const { return port_ != 0u; }
    [[nodiscard]] std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/file.zip"; }
    void hold(std::string bytes) {
        const std::lock_guard<std::mutex> lock(mutex_);
        bytes_ = std::move(bytes);
    }
    // Every request gets this answer instead of the file; 0: the file again.
    void answer(int status) { status_ = status; }
    [[nodiscard]] unsigned requests() const { return requests_; }

private:
    static void close_socket(Socket socket) {
#if defined(_WIN32)
        closesocket(socket);
#else
        ::close(socket);
#endif
    }
    static bool send_all(Socket socket, const char* data, std::size_t bytes) {
        while (bytes != 0u) {
            const auto sent = ::send(socket, data, static_cast<int>(std::min<std::size_t>(bytes, 1u << 16u)), 0);
            if (sent <= 0) return false;
            data += sent;
            bytes -= static_cast<std::size_t>(sent);
        }
        return true;
    }

    void serve() {
        for (;;) {
            const Socket client = ::accept(listener_, nullptr, nullptr);
            if (stopping_) {
                if (client != kNone) close_socket(client);
                return;
            }
            if (client == kNone) continue;
            std::string request;
            char part[2048];
            while (request.find("\r\n\r\n") == std::string::npos && request.size() < 65536u) {
                const auto got = ::recv(client, part, sizeof(part), 0);
                if (got <= 0) break;
                request.append(part, static_cast<std::size_t>(got));
            }
            if (request.find("\r\n\r\n") != std::string::npos) reply(client, request);
#if defined(_WIN32)
            ::shutdown(client, SD_SEND);
#else
            ::shutdown(client, SHUT_WR);
#endif
            while (::recv(client, part, sizeof(part), 0) > 0) {
            }
            close_socket(client);
        }
    }

    void reply(Socket client, const std::string& request) {
        ++requests_;
        std::string bytes;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            bytes = bytes_;
        }
        const int status = status_;
        std::string head;
        std::size_t from = 0u;
        std::size_t count = status == 0 ? bytes.size() : 0u;
        std::string lower = request;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
        const std::size_t range = lower.find("\r\nrange: bytes=");
        if (status != 0) {
            head = "HTTP/1.1 " + std::to_string(status) + " No\r\n";
        } else if (range != std::string::npos) {
            char* end = nullptr;
            from = static_cast<std::size_t>(std::strtoull(lower.c_str() + range + 15u, &end, 10));
            const std::size_t last =
                end != nullptr && *end == '-' && end[1] >= '0' && end[1] <= '9' ? static_cast<std::size_t>(std::strtoull(end + 1, nullptr, 10)) : SIZE_MAX - 1u;
            if (from >= bytes.size()) {
                head = "HTTP/1.1 416 No\r\n";
                count = 0u;
            } else {
                count = std::min(bytes.size(), last + 1u) - from;
                head = "HTTP/1.1 206 Partial\r\nContent-Range: bytes " + std::to_string(from) + "-" + std::to_string(from + count - 1u) + "/" +
                       std::to_string(bytes.size()) + "\r\n";
            }
        } else {
            head = "HTTP/1.1 200 OK\r\n";
        }
        head += "Content-Length: " + std::to_string(count) + "\r\nContent-Type: application/octet-stream\r\nConnection: close\r\n\r\n";
        if (send_all(client, head.data(), head.size()) && !lower.starts_with("head ")) (void)send_all(client, bytes.data() + from, count);
    }

    std::mutex mutex_;
    std::string bytes_;
    std::atomic<int> status_{0};
    std::atomic<unsigned> requests_{0u};
    std::atomic<bool> stopping_{false};
    Socket listener_ = kNone;
    std::uint16_t port_ = 0u;
    std::thread thread_;
};

}  // namespace galaxy::test
