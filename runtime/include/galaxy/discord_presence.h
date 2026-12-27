#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

// Discord Rich Presence over the Discord desktop app's local IPC (discord-ipc-N: a named pipe on Windows, a Unix
// socket on macOS and Linux): what the player is
// doing, in the game's own words (its galaxy and star names, in the played language). A worker thread does all of it;
// while Discord is not running it retries every 15 s and the game never waits on it. A mod's own status (svc.presence,
// luma_presence.cpp) stands over the game's while it is set, with a party others can ask to join.
namespace galaxy::discord {

struct Activity {
    std::string details;  // first line: the galaxy, or "Choosing a file"
    std::string state;    // second line: the star, or the Power Star count
    // The rest is a mod's; empty and 0: left out (the game's status sends none of it).
    std::int64_t start = 0;  // Unix seconds; 0: when the game started, as the game's own status
    std::int64_t end = 0;    // Unix seconds the party's time runs out
    std::string party_id;
    std::uint32_t party_size = 0;
    std::uint32_t party_max = 0;
    std::string join_secret;  // never logged
    std::string large_text;   // empty: the game's name
    std::string small_image;  // an image of Nebula's Discord application, or a URL
    std::string small_text;

    bool operator==(const Activity&) const = default;
};

// What Discord tells a mod that listens.
struct Event {
    enum Kind { Join, JoinRequest } kind = Join;
    std::string secret;     // Join: the join_secret of the party joined
    std::string user_id;    // JoinRequest: Discord's number of the person asking
    std::string user_name;  // and their name (their display name where Discord sends one)
};

// Where the worker stands.
enum class State : std::uint32_t { Off = 0, Waiting = 1, Connected = 2 };

constexpr std::size_t kSecretMost = 128;   // Discord's limit of a secret and of a party id
constexpr std::size_t kFrameMost = 65536;  // bytes of a frame from Discord; more ends the connection

// Whether this system has the Discord desktop app's IPC (Windows, macOS, Linux; not Android or iOS): the GENERAL page
// offers DISCORD STATUS only then.
[[nodiscard]] bool supported() noexcept;
// Once, at start. An empty client id (no Discord application) keeps presence off.
void start(std::string client_id);
// The GENERAL page's DISCORD STATUS, read by the worker each second (off clears the status and closes the pipe).
void set_enabled_provider(bool (*provider)());
// What the player is doing now; sent when it changes.
void set_activity(const Activity& activity);
// The mod's status over the game's (null: the game's again). Sent at most 5 times in 20 s, as Discord takes them; the
// last one always goes out.
void set_override(const Activity* activity);
// `fn` hears join and join-request events, on the worker thread, from when the subscription is in; null stops, and no
// call is running when this returns. fn must not call listen.
void listen(void (*fn)(void* user, const Event& event), void* user);
// Answers a join request: an invite to the party, or no. Dropped when Discord is not connected.
void reply(std::string user_id, bool accept);
[[nodiscard]] State state() noexcept;
// What a frame from Discord says; false: neither event, or not of the form one has. For the worker and tests.
[[nodiscard]] bool read_event(std::string_view json, Event& out);
// RC9: from the shutdown, before static destructors run. The worker clears the status and closes the pipe, then ends;
// it is joined if it ends within `limit` (each pipe write is bounded at 2 s: pass at least that). False when it had not
// ended by then: it is left to end by itself, and its state is never destroyed. start may run again after a true.
bool stop(std::chrono::milliseconds limit);

namespace detail {
// Tests: the worker connects to `name` + 0..9 (Windows: a pipe name such as \\.\pipe\x-; elsewhere a folder holding
// discord-ipc-0..9) in place of Discord's own. Empty: Discord's.
void set_pipe_for_tests(std::string name);
// The time in which Discord takes 5 changes (20 s).
void set_updates_time_for_tests(std::int64_t milliseconds);
}  // namespace detail

// The protocol's pieces, for tests: a frame (opcode, length, both little-endian, then the JSON), the handshake and
// the SET_ACTIVITY command (an empty activity clears the status).
std::string frame(std::uint32_t opcode, std::string_view json);
std::string handshake_json(std::string_view client_id);
std::string set_activity_json(std::uint32_t pid, const Activity& activity, std::int64_t start_seconds,
                              std::uint32_t nonce, bool clear);
std::string json_string(std::string_view text);

}  // namespace galaxy::discord
