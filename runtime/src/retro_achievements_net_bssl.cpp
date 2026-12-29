// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Linux and Android: the game's own BoringSSL and Mozilla's roots (third_party/boringssl.cmake), as luma_net.cpp.
#include "retro_achievements_net.h"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdlib>

#include "net_roots.inc"  // kNetRoots

namespace galaxy::retro {
namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNone = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNone = -1;
void close_socket(Socket s) { ::close(s); }
#endif

Socket connect_to(const std::string& name, unsigned short port) {
#if defined(_WIN32)
    static const bool ready = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!ready) return kNone;
#endif
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(name.c_str(), std::to_string(port).c_str(), &hints, &found) != 0) return kNone;
    Socket out = kNone;
    for (const addrinfo* at = found; at != nullptr && out == kNone; at = at->ai_next) {
        const Socket s = ::socket(at->ai_family, at->ai_socktype, at->ai_protocol);
        if (s == kNone) continue;
#if defined(_WIN32)
        const DWORD wait = 15000;
#else
        const timeval wait{15, 0};
#endif
        // The send limit also bounds connect on Linux.
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
        if (::connect(s, at->ai_addr, static_cast<int>(at->ai_addrlen)) == 0) {
            out = s;
        } else {
            close_socket(s);
        }
    }
    freeaddrinfo(found);
    return out;
}

std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    return text;
}

// The status and body of a whole HTTP/1.1 answer; 0 for one that is cut off.
int parse(const std::string& whole, bool closed_well, std::string& answer) {
    const std::size_t end = whole.find("\r\n\r\n");
    if (end == std::string::npos || whole.rfind("HTTP/1.", 0) != 0 || end < 12u) return 0;
    const int status = std::atoi(whole.c_str() + 9);
    const std::string head = lowered(whole.substr(0, end + 2u));
    const std::string body = whole.substr(end + 4u);
    if (head.find("\r\ntransfer-encoding: chunked\r\n") != std::string::npos) {
        std::size_t at = 0u;
        for (;;) {
            const std::size_t line = body.find("\r\n", at);
            if (line == std::string::npos) return 0;
            const unsigned long size = std::strtoul(body.c_str() + at, nullptr, 16);
            if (size == 0u) return status;
            if (size > body.size() || line + 2u + size > body.size()) return 0;
            answer.append(body, line + 2u, size);
            at = line + 4u + size;
        }
    }
    const std::size_t length = head.find("\r\ncontent-length:");
    if (length != std::string::npos) {
        const unsigned long long size = std::strtoull(head.c_str() + length + 17u, nullptr, 10);
        if (body.size() < size) return 0;
        answer = body.substr(0, static_cast<std::size_t>(size));
        return status;
    }
    if (!closed_well) return 0;
    answer = body;
    return status;
}

}  // namespace

int tls_post(const std::string& name, unsigned short port, const std::string& path, const std::string& body,
             const std::string& content_type, const std::string& user_agent, std::string_view roots, std::string& answer) {
    answer.clear();
    bssl::UniquePtr<SSL_CTX> context(SSL_CTX_new(TLS_method()));
    bssl::UniquePtr<BIO> pem(BIO_new_mem_buf(roots.data(), static_cast<ossl_ssize_t>(roots.size())));
    if (context == nullptr || pem == nullptr || !SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION)) return 0;
    while (bssl::UniquePtr<X509> root{PEM_read_bio_X509(pem.get(), nullptr, nullptr, nullptr)}) {
        X509_STORE_add_cert(SSL_CTX_get_cert_store(context.get()), root.get());
    }
    ERR_clear_error();
    SSL_CTX_set_verify(context.get(), SSL_VERIFY_PEER, nullptr);
    const Socket s = connect_to(name, port);
    if (s == kNone) return 0;
    int status = 0;
    {
        bssl::UniquePtr<SSL> ssl(SSL_new(context.get()));
        if (ssl != nullptr && SSL_set_tlsext_host_name(ssl.get(), name.c_str()) && SSL_set1_host(ssl.get(), name.c_str()) &&
            SSL_set_fd(ssl.get(), static_cast<int>(s)) && SSL_connect(ssl.get()) == 1) {
            const std::string request = "POST " + path + " HTTP/1.1\r\nHost: " + name + "\r\nUser-Agent: " + user_agent +
                                        "\r\nContent-Type: " + content_type +
                                        "\r\nContent-Length: " + std::to_string(body.size()) +
                                        "\r\nConnection: close\r\n\r\n" + body;
            if (SSL_write(ssl.get(), request.data(), static_cast<int>(request.size())) == static_cast<int>(request.size())) {
                std::string whole;
                char buffer[16 * 1024];
                int got = 0;
                while ((got = SSL_read(ssl.get(), buffer, sizeof(buffer))) > 0 && whole.size() <= kAnswerMost) {
                    whole.append(buffer, static_cast<std::size_t>(got));
                }
                if (whole.size() <= kAnswerMost) {
                    status = parse(whole, SSL_get_error(ssl.get(), got) == SSL_ERROR_ZERO_RETURN, answer);
                }
            }
        }
    }
    close_socket(s);
    ERR_clear_error();
    return status;
}

#if !defined(_WIN32) && !defined(__APPLE__)
int https_post(const std::string& url, const std::string& body, const std::string& content_type,
               const std::string& user_agent, std::string& answer) {
    answer.clear();
    if (url.rfind(kSite, 0) != 0) return 0;
    return tls_post("retroachievements.org", 443, url.substr(kSite.size() - 1u), body, content_type, user_agent,
                    {reinterpret_cast<const char*>(kNetRoots), sizeof(kNetRoots)}, answer);
}
#endif

}  // namespace galaxy::retro
