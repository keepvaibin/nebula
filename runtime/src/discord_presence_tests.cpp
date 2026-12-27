// Discord Rich Presence: the IPC frames and JSON the worker sends (galaxy/discord_presence.h).
#include "galaxy/discord_presence.h"
#include "galaxy/luma_presence_service.h"
#include "damaged_bytes.h"

#include <luma_presence.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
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
    // `script`: once a frame holds `first`, the frames `second` are sent after it (once).
    using Script = std::vector<std::pair<std::string, std::string>>;
    FakeDiscord(std::string base, bool silent, Script script = {})
        : base_(std::move(base)), silent_(silent), script_(std::move(script)) {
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
            for (auto& [when, answer] : script_) {
                if (!when.empty() && json.find(when) != std::string::npos) {
                    send_all(answer);
                    when.clear();
                }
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
    Script script_;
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

// ---- svc.presence (luma_presence.cpp) against the stand-in ----

std::mutex g_posted_lock;
std::vector<LumaEventNode*> g_posted;
int g_reports = 0;

const LumaServiceKernel& kernel() {
    static const LumaServiceKernel k = [] {
        LumaServiceKernel out{};
        out.size = sizeof(out);
        out.mod_id = [](const LumaMod*) { return "presence-tests"; };
        out.mod_live = [](const LumaMod*) -> std::int32_t { return 1; };
        out.game_thread = []() -> std::int32_t { return 1; };
        out.report = [](const LumaMod*, const char* where, std::uint32_t code, const char* const*, std::uint32_t) {
            std::printf("  (report %u at %s)\n", code, where);
            ++g_reports;
        };
        out.unknown_mod = [](const char*) {};
        out.post = [](LumaEventNode* node) -> std::int32_t {
            const std::lock_guard<std::mutex> lock(g_posted_lock);
            g_posted.push_back(node);
            return LUMA_OK;
        };
        out.call = [](const LumaMod*, const char*, LumaEventFn fn, void* user, const LumaEvent* event) -> std::int32_t {
            fn(user, event);
            return LUMA_OK;
        };
        out.copy_in = [](const LumaMod*, void* dest, const void* source, std::uint64_t size) -> std::int32_t {
            std::memcpy(dest, source, static_cast<std::size_t>(size));
            return LUMA_OK;
        };
        out.copy_out = out.copy_in;
        out.copy_text = [](const LumaMod*, const char* text, char* to, std::uint64_t cap, std::uint64_t* length) -> std::int32_t {
            std::size_t size = 0;
            while (size + 1u < cap && text[size] != '\0') ++size;
            std::memcpy(to, text, size);
            to[size] = '\0';
            if (length != nullptr) *length = size;
            return text[size] == '\0' ? LUMA_OK : LUMA_E_TOO_LARGE;
        };
        out.mod_code = [](const LumaMod*, const void*) -> std::int32_t { return 1; };
        return out;
    }();
    return k;
}

struct Got {
    std::vector<std::string> joins;
    std::vector<LumaPresenceJoin> asks;
};
void on_presence(void* user, const LumaEvent* event) {
    Got& got = *static_cast<Got*>(user);
    if (event->kind == LUMA_PRESENCE_EVENT_JOIN) {
        got.joins.emplace_back(static_cast<const LumaPresenceJoin*>(event->data)->secret);
    } else if (event->kind == LUMA_PRESENCE_EVENT_JOIN_REQUEST) {
        got.asks.push_back(*static_cast<const LumaPresenceJoin*>(event->data));
    }
}
void frames() {
    std::vector<LumaEventNode*> now;
    {
        const std::lock_guard<std::mutex> lock(g_posted_lock);
        now.swap(g_posted);
    }
    for (LumaEventNode* node : now) node->deliver(node);
}

std::atomic<bool> g_status_on{true};

void events_of_the_wire() {
    using namespace galaxy::discord;
    Event e;
    expect(read_event("{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"abc\"}}", e) &&
               e.kind == Event::Join && e.secret == "abc",
           "a join event is read");
    expect(read_event("{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN_REQUEST\",\"data\":{\"user\":{\"id\":\"42\","
                      "\"username\":\"ab\",\"global_name\":\"Zo\xC3\xAB \\ud83c\\udf1f\",\"avatar\":null}}}",
                      e) &&
               e.kind == Event::JoinRequest && e.user_id == "42" && e.user_name == "Zo\xC3\xAB \xF0\x9F\x8C\x9F",
           "a join request is read, its name in any script");
    const char* const bad[] = {
        "",
        "{",
        "[]",
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":5}}",
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"a\\u0000b\"}}",
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"a\\nb\"}}",
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"\xC0\xAF\"}}",
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN_REQUEST\",\"data\":{\"user\":{\"id\":\"4x\",\"username\":\"ab\"}}}",
        "{\"cmd\":\"SET_ACTIVITY\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"abc\"}}",
    };
    for (const char* text : bad) expect(!read_event(text, e), "a frame of another form is no event");
    expect(!read_event("{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"" +
                           std::string(129, 'a') + "\"}}",
                       e),
           "a secret longer than Discord's is refused");
    expect(!read_event(std::string(100000, '['), e), "a deep frame is refused");

    Activity a{"Dome", "Two of four"};
    a.party_id = "p1";
    a.party_size = 2;
    a.party_max = 4;
    a.join_secret = "s3cret";
    a.start = 100;
    a.end = 200;
    a.large_text = "Big";
    a.small_image = "star";
    a.small_text = "Small";
    const std::string json = set_activity_json(1u, a, 5, 1u, false);
    for (const char* part : {"\"party\":{\"id\":\"p1\",\"size\":[2,4]}", "\"secrets\":{\"join\":\"s3cret\"}",
                             "\"timestamps\":{\"start\":100,\"end\":200}", "\"large_text\":\"Big\"",
                             "\"small_image\":\"star\",\"small_text\":\"Small\""}) {
        expect(json.find(part) != std::string::npos, part);
    }
}

#if defined(_WIN32) || defined(NEBULA_TEST_SOCKET)
// What Discord's pipe could hold when another program sits at its end.
void damaged_frames() {
    using namespace galaxy::discord;
    const std::string good[] = {
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN\",\"data\":{\"secret\":\"abc\"}}",
        "{\"cmd\":\"DISPATCH\",\"evt\":\"ACTIVITY_JOIN_REQUEST\",\"data\":{\"user\":{\"id\":\"42\",\"username\":\"toad\","
        "\"global_name\":\"Kinopio \xE3\x82\xAD \\u30ad\\ud83d\\ude00\"}}}",
        "{\"a\":[1,-2.5e3,true,false,null,[[[{}]]]],\"b\":\"\\n\\t\\\\\\\"\"}",
    };
    const auto plain = [](const std::string& text, std::size_t most) {
        if (text.empty() || text.size() > most) return false;
        for (const char c : text) {
            if (static_cast<unsigned char>(c) < 0x20u || c == 0x7F) return false;
        }
        return true;
    };
    galaxy::tests::Damage damage(4201u);
    unsigned read = 0u;
    bool within = true;
    for (int i = 0; i < 200000; ++i) {
        Event e;
        if (!read_event(damage.of(good), e)) continue;
        ++read;
        within &= e.kind == Event::Join ? plain(e.secret, kSecretMost)
                                        : plain(e.user_name, 127u) && !e.user_id.empty() && e.user_id.size() <= 24u &&
                                              e.user_id.find_first_not_of("0123456789") == std::string::npos;
    }
    expect(within, "what a damaged frame says is within the limits");
    expect(read > 100u && read < 100000u, "some damaged frames still read and most do not");
}

void presence_service() {
    using namespace galaxy::discord;
    const LumaServiceProvider* const provider = galaxy::luma_presence::providers().front();
    provider->registered(provider->user, &kernel());
    const auto* const presence = reinterpret_cast<const LumaPresenceService*>(provider->table);
    const LumaMod* const mod = reinterpret_cast<const LumaMod*>(&g_posted_lock);
    const LumaMod* const other = reinterpret_cast<const LumaMod*>(&g_posted);

    const auto event = [](const char* evt, const std::string& data) {
        return frame(1u, std::string("{\"cmd\":\"DISPATCH\",\"evt\":\"") + evt + "\",\"data\":" + data + "}");
    };
    const std::string script =
        frame(3u, "{\"ping\":1}") + frame(1u, "not json") + event("ACTIVITY_JOIN", "{\"secret\":\"party-7\"}") +
        event("ACTIVITY_JOIN_REQUEST", "{\"user\":{\"id\":\"1234\",\"username\":\"friend\"}}");
    FakeDiscord discord(test_base("service"), false, {{"\"ACTIVITY_JOIN_REQUEST\",\"args\"", script}});
    expect(discord.listening(), "presence: the stand-in listens");
    detail::set_pipe_for_tests(test_base("service"));
    set_enabled_provider([] { return g_status_on.load(); });
    set_activity(Activity{"Good Egg Galaxy", "Dino Piranha"});
    start("123");
    expect(discord.wait_for("Good Egg Galaxy", std::chrono::seconds(5)), "presence: the game's status first");
    expect(!discord.wait_for("SUBSCRIBE", std::chrono::milliseconds(300)), "presence: no subscription without a mod");

    LumaPresenceActivity activity{};
    activity.size = sizeof(activity);
    activity.details = "Race night";
    activity.party_id = "party-7";
    activity.party_size = 1;
    activity.party_max = 4;
    activity.join_secret = "secret-7";
    LumaPresenceActivity bad = activity;
    bad.party_size = 5;
    expect(presence->set(mod, &bad) == LUMA_E_ARGUMENT, "presence: more players than places is refused");
    bad = activity;
    bad.party_id = nullptr;
    bad.party_max = 0;
    bad.party_size = 0;
    expect(presence->set(mod, &bad) == LUMA_E_ARGUMENT, "presence: a secret without a party is refused");
    bad = activity;
    bad.details = "x";
    expect(presence->set(mod, &bad) == LUMA_E_ARGUMENT, "presence: a text of one byte is refused");
    bad = activity;
    bad.state = "\xff\xfe";
    expect(presence->set(mod, &bad) == LUMA_E_ARGUMENT, "presence: a text that is not UTF-8 is refused");
    const std::string long_text(129, 'a');
    bad.state = long_text.c_str();
    expect(presence->set(mod, &bad) == LUMA_E_ARGUMENT, "presence: a text of 129 bytes is refused");
    bad = activity;
    bad.size = 8;
    expect(presence->set(mod, &bad) == LUMA_E_ARGUMENT, "presence: a short struct is refused");

    expect(presence->set(mod, &activity) == LUMA_OK, "presence: a status is set");
    expect(discord.wait_for("Race night", std::chrono::seconds(5)), "presence: the mod's status is shown");
    expect(presence->set(other, &activity) == LUMA_E_BUSY && presence->clear(other) == LUMA_E_BUSY &&
               presence->watch(other, on_presence, nullptr) == LUMA_E_BUSY,
           "presence: a second mod gets BUSY");
    set_activity(Activity{"Honeyhive Galaxy", ""});
    expect(!discord.wait_for("Honeyhive", std::chrono::milliseconds(1500)), "presence: the game's status waits under the mod's");

    std::uint32_t where = 9;
    expect(presence->status(mod, &where) == LUMA_OK && where == LUMA_PRESENCE_SHOWN, "presence: connected");
    expect(presence->reply(mod, "1234", 1) == LUMA_E_ABSENT, "presence: nobody asked yet: no invite");
    Got got;
    expect(presence->watch(mod, on_presence, &got) == LUMA_OK, "presence: watching");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((got.joins.empty() || got.asks.empty()) && std::chrono::steady_clock::now() < deadline) {
        frames();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(got.joins.size() == 1u && got.joins[0] == "party-7", "presence: the join event arrives with its secret");
    expect(got.asks.size() == 1u && std::strcmp(got.asks[0].id, "1234") == 0 && std::strcmp(got.asks[0].name, "friend") == 0,
           "presence: the join request arrives with the person");
    expect(discord.wait_for("\"ping\":1", std::chrono::seconds(2)), "presence: a ping is answered");
    expect(presence->reply(mod, "999", 1) == LUMA_E_ABSENT, "presence: an id that did not ask is not invited");
    expect(presence->reply(mod, "1234", 1) == LUMA_OK, "presence: the person is invited");
    expect(discord.wait_for("SEND_ACTIVITY_JOIN_INVITE\",\"args\":{\"user_id\":\"1234\"}", std::chrono::seconds(5)),
           "presence: the invite goes to Discord");
    expect(presence->reply(mod, "1234", 0) == LUMA_E_ABSENT, "presence: a request is answered once");

    expect(presence->clear(mod) == LUMA_OK, "presence: cleared");
    expect(discord.wait_for("Honeyhive", std::chrono::seconds(5)), "presence: the game's status again after clear");
    expect(presence->set(other, &activity) == LUMA_E_BUSY, "presence: held while the mod still watches");
    expect(presence->watch(mod, nullptr, nullptr) == LUMA_OK, "presence: stops watching");
    LumaPresenceActivity second = activity;
    second.details = "Second mod";
    expect(presence->set(other, &second) == LUMA_OK, "presence: free for another mod");
    expect(discord.wait_for("Second mod", std::chrono::seconds(5)), "presence: and shown");
    set_activity(Activity{"Battlerock Galaxy", ""});
    provider->mod_gone(provider->user, other);
    expect(discord.wait_for("Battlerock", std::chrono::seconds(5)), "presence: the game's status when the mod stops");

    // DISCORD STATUS off: nothing more is sent, the calls still answer.
    g_status_on = false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    second.details = "Never sent";
    expect(presence->set(mod, &second) == LUMA_OK, "presence: set answers with the setting off");
    expect(!discord.wait_for("Never sent", std::chrono::milliseconds(1500)), "presence: nothing reaches Discord when off");
    expect(presence->status(mod, &where) == LUMA_OK && where == LUMA_PRESENCE_OFF, "presence: status says off");
    provider->mod_gone(provider->user, mod);
    g_status_on = true;
    expect(stop(std::chrono::milliseconds(2500)), "presence: the worker stops");
    detail::set_pipe_for_tests({});
}

// Discord takes 5 status changes in 20 s (here in 3): of twelve in a moment five go out, then the last one alone.
void status_changes_are_counted() {
    using namespace galaxy::discord;
    FakeDiscord discord(test_base("rate"), false);
    expect(discord.listening(), "rate: the stand-in listens");
    detail::set_pipe_for_tests(test_base("rate"));
    detail::set_updates_time_for_tests(3000);
    const auto sent = [&discord] {
        int n = 0;
        for (const FakeDiscord::Frame& f : discord.frames()) n += f.json.find("SET_ACTIVITY") != std::string::npos;
        return n;
    };
    set_activity(Activity{"Burst 0.", ""});
    start("123");
    expect(discord.wait_for("Burst 0.", std::chrono::seconds(5)), "rate: the first is shown");
    for (int i = 1; i <= 12; ++i) {
        set_activity(Activity{"Burst " + std::to_string(i) + ".", ""});
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    expect(sent() == 5, "rate: five changes and no more");
    expect(discord.wait_for("Burst 12.", std::chrono::seconds(8)), "rate: the last one follows when it may");
    expect(sent() == 6, "rate: and none of those between");
    expect(stop(std::chrono::milliseconds(2500)), "rate: the worker stops");
    detail::set_updates_time_for_tests(20000);
    detail::set_pipe_for_tests({});
}

// A frame that says it is a megabyte long: the worker leaves at once instead of waiting for it.
void a_frame_too_long_ends_the_connection() {
    using namespace galaxy::discord;
    const std::string header("\x01\0\0\0\0\0\x10\0", 8u);
    FakeDiscord discord(test_base("long"), false, {{"Long frame", header + "{\"cmd\":"}});
    expect(discord.listening(), "long: the stand-in listens");
    detail::set_pipe_for_tests(test_base("long"));
    set_activity(Activity{"Long frame", ""});
    start("123");
    expect(discord.wait_for("Long frame", std::chrono::seconds(5)), "long: the status is shown");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!discord.ended() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    expect(discord.ended(), "long: the worker closes the pipe");
    expect(stop(std::chrono::milliseconds(2500)), "long: the worker stops");
    detail::set_pipe_for_tests({});
}
#endif
#endif

}  // namespace

int main() {
    damaged_frames();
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
    presence_service();
    status_changes_are_counted();
    a_frame_too_long_ends_the_connection();
    events_of_the_wire();
#endif
    // A stop with nothing started is done at once.
    expect(stop(std::chrono::milliseconds(10)), "stop without a worker");

    if (s_failures == 0) std::printf("discord presence: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
