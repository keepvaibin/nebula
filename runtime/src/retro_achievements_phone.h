// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// "Sign in with your phone" (docs/using-nebula/retroachievements.md): the game serves one small page on the local
// network. The QR code carries the page's address and, after the #, a key that is never sent. The page seals the name
// and password with it. Plain HTTP: someone who can change pages on that network could defeat it, and the page says so.
#pragma once

#include "retro_achievements_crypto.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace galaxy::retro {

struct PhoneTexts {
    std::string language = "en";
    std::string title, intro, user, password, button, sent, failed, expired, warning;
};

struct PhoneSignInResult {
    std::string user;
    std::string password;
};

// One code's life: the requests answered, with no sockets of its own.
class PhoneSignIn {
public:
    static constexpr std::uint64_t kLifeMs = 120'000u;
    static constexpr unsigned kTries = 5u;
    static constexpr std::size_t kRequestMost = 4096u;

    // `host`: the address and port the page is served at, "192.168.1.20:51234"; a request naming another is refused.
    PhoneSignIn(const Key& key, std::string host, PhoneTexts texts, std::uint64_t now_ms);

    [[nodiscard]] std::string url() const;
    // The whole answer for a whole request. `peer`: the sender's IPv4 address, the first number highest.
    [[nodiscard]] std::string handle(std::uint32_t peer, std::string_view request, std::uint64_t now_ms);
    // Nothing more is taken: a sign-in arrived, the tries ran out or the time did.
    [[nodiscard]] bool over(std::uint64_t now_ms) const;
    [[nodiscard]] std::optional<PhoneSignInResult> take();

    // The length of the request's head and body when `received` holds all of it; 0 to read on; npos to give up.
    [[nodiscard]] static std::size_t complete(std::string_view received);
    [[nodiscard]] static bool private_peer(std::uint32_t peer);
    [[nodiscard]] static std::string base64url(std::string_view bytes);

private:
    Key key_;
    std::string host_;
    PhoneTexts texts_;
    std::uint64_t until_;
    unsigned tries_ = 0u;
    bool used_ = false;
    std::optional<PhoneSignInResult> result_;
};

// The listener, open from start to stop (or to the code's end). Its own thread.
class PhoneServer {
public:
    PhoneServer();
    ~PhoneServer();
    // `loopback`: 127.0.0.1 alone (test runs; no firewall question). False with no local network or no socket.
    bool start(const PhoneTexts& texts, bool loopback);
    void stop();
    [[nodiscard]] std::string url() const;
    [[nodiscard]] bool open() const;
    [[nodiscard]] std::optional<PhoneSignInResult> take();

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Bytes from the system's random source; false when it gives none.
[[nodiscard]] bool random_bytes(void* out, std::size_t size);

}  // namespace galaxy::retro
