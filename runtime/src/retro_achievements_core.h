// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One RetroAchievements session over rcheevos' rc_client, with no platform or network code of its own: the host gives it
// the way to send a request and write a file, and calls it from one thread at a time. Casual mode only.
#pragma once

#include "retro_achievements_memory.h"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct rc_client_t;
struct rc_api_request_t;
struct rc_api_server_response_t;

namespace galaxy::retro {

struct HttpRequest {
    std::uint64_t id = 0u;
    std::string url;   // https://retroachievements.org/...
    std::string body;  // may hold the password or the token: never written or logged
    std::string content_type;
};

class Env {
public:
    virtual ~Env() = default;
    // Sends; the answer comes back through Session::complete, on the thread that calls the session.
    virtual void send(HttpRequest request) = 0;
    // Writes (or with `remove`, deletes) a file, in the order asked and before any request sent after it.
    virtual void write_file(const std::filesystem::path& path, std::string contents, bool remove) = 0;
    virtual std::int64_t unix_time() = 0;
    virtual std::uint64_t milliseconds() = 0;
    virtual void log(const std::string& line) = 0;
};

enum class State {
    SignedOut,
    SigningIn,
    LoadingSet,
    Ready,
    NoDiscHash,      // no hash is known for this copy
    UnknownDisc,     // the server does not know this hash
    BadCredentials,  // the user name and password, or the token, were refused
    TokenExpired,
    NoConnection,  // nothing answered and nothing is kept from before
    ServerError,
};

struct Status {
    State state = State::SignedOut;
    bool offline = false;  // the last request got no answer
    std::string user;
    std::string detail;  // the server's words for an error
    unsigned supported = 0u;
    unsigned total = 0u;
    unsigned unsent = 0u;  // unlocks waiting to be sent
};

struct Unlock {
    std::uint32_t id = 0u;
    std::string title;
};

struct Credentials {
    std::string user;
    std::string token;
};

class Session {
public:
    // `folder`: the queue and the cache. `disc_hash`: RetroAchievements' hash of the disc, empty when unknown.
    Session(Env& env, std::filesystem::path folder, std::string disc_hash, std::string_view disc_id);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void login_password(const std::string& user, const std::string& password);
    void login_token(const std::string& user, const std::string& token);
    // `drop_unsent`: the unlocks not sent yet are deleted; else they stay for the next sign-in of the same account.
    void sign_out(bool drop_unsent);

    // The answer to a request: an HTTP status, or 0 or less for none.
    void complete(std::uint64_t id, int status, const std::string& body);
    // Once a game step with the game's state.
    void frame(const NebulaRetroState& state);
    // Without the game's state (no game scene): pings and retries only.
    void idle();

    [[nodiscard]] Status status() const;
    // True once after a sign-in gave a new user name and token (to be kept by the host).
    [[nodiscard]] bool take_credentials(Credentials& out);
    [[nodiscard]] bool take_unlock(Unlock& out);
    // The hardcore setting as rc_client has it: always false.
    [[nodiscard]] bool hardcore() const;

    // Unlocks waiting in `folder` for `user`.
    [[nodiscard]] static unsigned unsent_in(const std::filesystem::path& folder, const std::string& user);
    [[nodiscard]] static std::filesystem::path queue_path(const std::filesystem::path& folder, const std::string& user);

    static constexpr std::size_t kQueueMost = 512u;
    static constexpr unsigned kSettleSteps = 30u;  // steps after a load before rules are evaluated

private:
    struct Queued {
        std::uint32_t id = 0u;
        std::int64_t when = 0;
        std::string hash;
    };
    struct Pending {
        std::string kind;  // the request's r=
        void (*callback)(const rc_api_server_response_t*, void*) = nullptr;
        void* data = nullptr;
        std::uint32_t award = 0u;  // an unlock's id
        bool flush = false;        // a queued unlock of an earlier run, sent by us
    };

    static std::uint32_t read_memory(std::uint32_t address, std::uint8_t* out, std::uint32_t bytes, rc_client_t* client);
    static void refuse(void (*callback)(const rc_api_server_response_t*, void*), void* data);
    static void server_call(const rc_api_request_t* request, void (*callback)(const rc_api_server_response_t*, void*),
                            void* data, rc_client_t* client);
    void on_logged_in(int result, const char* message);
    void on_game_loaded(int result, const char* message);
    void load_game();
    void apply_support();
    void load_queue();
    void save_queue();
    void queue_unlock(std::uint32_t id, const std::string& hash);
    void unqueue(std::uint32_t id);
    void flush_one();
    void deliver(const Pending& pending, int status, const std::string& body);
    [[nodiscard]] std::filesystem::path cache_path(const std::string& kind) const;

    Env& env_;
    std::filesystem::path folder_;
    std::string hash_;
    MemoryImage image_;
    std::string disc_;
    rc_client_t* client_ = nullptr;
    std::map<std::uint64_t, Pending> pending_;
    std::uint64_t next_id_ = 1u;
    Status status_;
    Credentials credentials_;
    bool credentials_new_ = false;
    std::string token_;  // for this run's offline sign-in and resends
    std::deque<Unlock> unlocks_;
    std::vector<Queued> queue_;
    std::set<std::uint32_t> in_flight_;  // unlocks rc_client is sending and retrying itself
    std::uint32_t generation_ = 0u;
    unsigned settle_ = 0u;
    bool in_play_ = false;
    bool game_loaded_ = false;
    bool flushing_ = false;
    std::uint64_t flush_after_ = 0u;
    std::uint64_t retry_login_at_ = 0u;
    std::shared_ptr<bool> alive_;
};

}  // namespace galaxy::retro
