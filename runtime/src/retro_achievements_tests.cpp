// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RetroAchievements against a stand-in server in this process: nothing here reaches any network but 127.0.0.1.
//   --qr TEXT  prints the code's modules (tools/retro_phone_test.py reads them back with a QR reader)
//   --tls PORT ROOTS  posts to localhost:PORT with those roots (the Linux and Android client) and prints the answer
//   --serve    serves the phone page on 127.0.0.1, prints its address and then what arrived
#include "retro_achievements_core.h"
#include "retro_achievements_crypto.h"
#include "retro_achievements_net.h"
#include "retro_achievements_phone.h"
#include "retro_achievements_qr.h"

#include "galaxy/atomic_file.h"

#include <chrono>
#include "galaxy/disc_hash_file.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace galaxy::retro;

namespace {

int failures = 0;
void check(bool good, const char* what, int line) {
    if (!good) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
        ++failures;
    }
}
#define CHECK(...) check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

constexpr const char* kHash = "0128a1e25b16d967b8dd3e404076efbc";

// The chain to the lives, as a set's rule writes it: the root, four pointers, then the field.
const std::string kChain =
    "I:0xG006a1228&536870911_I:0xG0000000c&536870911_I:0xG00000008&536870911_"
    "I:0xG0000000c&536870911_I:0xG00000000&536870911_I:0xG00000008&536870911_";

std::string achievement(int id, const std::string& rule) {
    return "{\"ID\":" + std::to_string(id) + ",\"Title\":\"Achievement " + std::to_string(id) +
           "\",\"Description\":\"d\",\"Flags\":3,\"Points\":5,\"MemAddr\":\"" + rule +
           "\",\"Author\":\"a\",\"BadgeName\":\"1\",\"Created\":1,\"Modified\":1}";
}

std::string the_set() {
    return "{\"Success\":true,\"GameId\":1234,\"Title\":\"Test Game\",\"ConsoleId\":19,"
           "\"ImageIconUrl\":\"http://media.retroachievements.org/Images/000001.png\","
           "\"RichPresencePatch\":\"Display:\\nLives @Number(0xH00000080)\","
           "\"Sets\":[{\"AchievementSetId\":7,\"GameId\":1234,\"Title\":\"Test Game\",\"Type\":\"core\","
           "\"ImageIconUrl\":\"http://media.retroachievements.org/Images/000001.png\",\"Achievements\":[" +
           achievement(1, kChain + "0xI00000004>=10") + "," +
           achievement(2, "0xH000000=82_" + kChain + "0xI00000004>=20") + "," +
           achievement(3, "0xH001234=1") + "," +
           // A chain to a place the table has not: its 0 would be true at once.
           achievement(4, "0xH000000=82_I:0xG006a1228&536870911_0xH00000080=0_" + kChain + "0xI00000004>=10") + "," +
           // An index the game changes: the place cannot be vouched for.
           achievement(5, kChain + "0xI00000004>=10_I:0xH000000_0xH000000=1") +
           "],\"Leaderboards\":[]}]}";
}

struct Sent {
    HttpRequest request;
    std::string kind;
};

struct FakeServer : Env {
    Session* session = nullptr;
    bool offline = false;
    bool expired = false;
    std::vector<HttpRequest> waiting;
    std::vector<std::string> seen;    // every request's body
    std::vector<std::string> awards;  // the awards that reached the server
    std::vector<std::string> lines;
    std::int64_t now = 1'800'000'000;
    std::uint64_t ms = 1'000u;

    void send(HttpRequest request) override {
        CHECK(request.url.rfind("https://retroachievements.org/", 0) == 0);
        waiting.push_back(std::move(request));
    }
    void write_file(const std::filesystem::path& path, std::string contents, bool remove) override {
        std::error_code error;
        if (remove) {
            std::filesystem::remove(path, error);
        } else {
            CHECK(galaxy::io::write_file_atomically(path, contents));
        }
    }
    std::int64_t unix_time() override { return now; }
    std::uint64_t milliseconds() override { return ms; }
    void log(const std::string& line) override { lines.push_back(line); }

    static bool is(const std::string& body, const char* kind) {
        return body.rfind(std::string("r=") + kind + "&", 0) == 0 || body == std::string("r=") + kind;
    }

    void answer() {
        while (!waiting.empty()) {
            const HttpRequest request = waiting.front();
            waiting.erase(waiting.begin());
            seen.push_back(request.body);
            if (offline) {
                session->complete(request.id, 0, "");
                continue;
            }
            std::string body = "{\"Success\":true}";
            int status = 200;
            if (expired) {
                status = 401;
                body = "{\"Success\":false,\"Error\":\"The access token has expired.\",\"Code\":\"expired_token\",\"Status\":401}";
            } else if (is(request.body, "login2")) {
                if (request.body.find("p=wrong") != std::string::npos) {
                    status = 401;
                    body = "{\"Success\":false,\"Error\":\"Invalid user/password combination.\",\"Code\":\"invalid_credentials\",\"Status\":401}";
                } else {
                    body = "{\"Success\":true,\"User\":\"Tester\",\"Token\":\"tok123\",\"Score\":0,\"SoftcoreScore\":0,\"Messages\":0}";
                }
            } else if (is(request.body, "achievementsets")) {
                body = the_set();
            } else if (is(request.body, "startsession")) {
                body = "{\"Success\":true,\"Unlocks\":[],\"ServerNow\":1800000000}";
            } else if (is(request.body, "awardachievement")) {
                awards.push_back(request.body);
                body = "{\"Success\":true,\"Score\":0,\"SoftcoreScore\":5,\"AchievementID\":1,\"AchievementsRemaining\":1}";
            }
            session->complete(request.id, status, body);
        }
    }
};

NebulaRetroState state_with(std::uint16_t lives, std::uint32_t generation = 1u) {
    NebulaRetroState state{};
    state.in_play = 1u;
    state.file_generation = generation;
    std::snprintf(state.scene, sizeof(state.scene), "%s", "Game");
    std::snprintf(state.stage, sizeof(state.stage), "%s", "EggStarGalaxy");
    state.lives = lives;
    state.mario = 1u;
    return state;
}

void play(Session& session, FakeServer& server, std::uint16_t lives, int steps, std::uint32_t generation = 1u) {
    for (int i = 0; i < steps; ++i) {
        server.ms += 16u;
        session.frame(state_with(lives, generation));
        server.answer();
    }
}

std::vector<std::uint32_t> unlocked(Session& session) {
    std::vector<std::uint32_t> out;
    Unlock unlock;
    while (session.take_unlock(unlock)) out.push_back(unlock.id);
    return out;
}

std::filesystem::path fresh_folder(const char* name) {
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::temp_directory_path(error) / "nebula-retro-tests" / name;
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);
    return folder;
}

// A setup builds the pak under another name: its hash follows it (platform/apple, platform/ios).
void disc_hash_file_tests() {
    const std::filesystem::path folder = fresh_folder("disc-hash");
    const std::filesystem::path pak = folder / "game.pak", built = folder / "game.pak.partial";
    const auto write = [](const std::filesystem::path& path, const char* text) { std::ofstream(path, std::ios::binary) << text; };
    const auto read = [](const std::filesystem::path& path) {
        std::ostringstream text;
        text << std::ifstream(path, std::ios::binary).rdbuf();
        return text.str();
    };
    write(galaxy::disc_hash_file(pak), "old");
    write(galaxy::disc_hash_file(built), "new");
    galaxy::move_disc_hash(built, pak);
    CHECK(read(folder / "game.pak.rahash") == "new");
    CHECK(!std::filesystem::exists(folder / "game.pak.partial.rahash"));
    galaxy::move_disc_hash(built, pak);  // the new pak has none
    CHECK(!std::filesystem::exists(folder / "game.pak.rahash"));
    write(galaxy::disc_hash_file(built), "half");
    galaxy::remove_disc_hash(built);
    CHECK(!std::filesystem::exists(folder / "game.pak.partial.rahash"));
}

void memory_tests() {
    MemoryImage image;
    image.set_disc("RMGE01");
    std::uint8_t b[8]{};
    CHECK(image.read(0u, b, 6u) == 6u && std::memcmp(b, "RMGE01", 6) == 0);
    CHECK(image.read(MemoryImage::kRootAddress, b, 4u) == 0u);  // no state yet
    NebulaRetroState state = state_with(0x0102u);
    state.star_bits = 0x01020304u;
    state.galaxy_count = 2u;
    std::snprintf(state.galaxies[1].name, sizeof(state.galaxies[1].name), "%s", "HoneyBeeKingdomGalaxy");
    state.galaxies[1].stars_owned = 0x0eu;
    state.galaxies[1].max_coins[7] = 0x1234u;
    image.update(state);
    const auto word = [&image](std::uint32_t at) {
        std::uint8_t w[4]{};
        CHECK(image.read(at, w, 4u) == 4u);
        return (std::uint32_t{w[0]} << 24) | (std::uint32_t{w[1]} << 16) | (std::uint32_t{w[2]} << 8) | w[3];
    };
    const auto follow = [&word](std::uint32_t at) { return word(at) & 0x1fffffffu; };
    const std::uint32_t system = follow(MemoryImage::kRootAddress);
    CHECK(word(MemoryImage::kRootAddress) == 0x90100000u);
    const std::uint32_t holder = follow(follow(follow(follow(system + 0x0c) + 0x08) + 0x0c));
    const std::uint32_t status = follow(holder + 0x08);
    CHECK(image.read(status + 4u, b, 2u) == 2u && b[0] == 0x01 && b[1] == 0x02);
    CHECK(word(status + 8u) == 0x01020304u);
    const std::uint32_t all = follow(holder + 0x0c);
    CHECK(word(all + 0x10) == 2u);
    const std::uint32_t second = follow(follow(all + 0x08) + 4u);
    CHECK(image.read(follow(second), b, 8u) == 8u && std::memcmp(b, "HoneyBee", 8) == 0);
    CHECK(image.read(second + 8u, b, 1u) == 1u && b[0] == 0x0e);
    CHECK(image.read(second + 0x0c + 14u, b, 2u) == 2u && b[0] == 0x12 && b[1] == 0x34);
    CHECK(image.read(follow(all + 0x08) + 8u, b, 4u) == 0u);  // past the list
    CHECK(image.read(second + 0x0a, b, 2u) == 0u);            // a gap of the layout
    CHECK(image.read(second + 8u, b, 4u) == 0u);              // part declared, part not: nothing
    CHECK(image.read(0x00123456u, b, 4u) == 0u && b[0] == 0);
    CHECK(image.read(0x13ffffffu, b, 4u) == 0u);
    image.clear();
    CHECK(image.read(status + 4u, b, 2u) == 0u);

    MemoryImage other;
    other.set_disc("RMGP01");
    other.update(state);
    CHECK(other.read(0u, b, 6u) == 6u && other.read(MemoryImage::kRootAddress, b, 4u) == 0u);
}

void session_tests() {
    const std::filesystem::path folder = fresh_folder("session");
    {
        // Sign in by name and password; a wrong one first.
        FakeServer server;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        CHECK(!session.hardcore());
        CHECK(server.waiting.empty() && server.seen.empty());
        session.login_password("Tester", "wrong");
        server.answer();
        CHECK(session.status().state == State::BadCredentials);
        Credentials credentials;
        CHECK(!session.take_credentials(credentials));
        session.login_password("Tester", "secret");
        server.answer();
        CHECK(session.take_credentials(credentials) && credentials.user == "Tester" && credentials.token == "tok123");
        CHECK(session.status().state == State::Ready);
        CHECK(!session.hardcore());
        CHECK(session.status().total == 5u && session.status().supported == 2u);
        bool told = false;
        for (const std::string& line : server.lines) told = told || line == "2 of 5 achievements can be tracked";
        CHECK(told);
        for (const std::string& line : server.lines) {
            CHECK(line.find("secret") == std::string::npos && line.find("tok123") == std::string::npos);
        }

        // Nothing is earned before the value was seen below the mark, nor on the title.
        play(session, server, 4u, 100);
        CHECK(unlocked(session).empty());
        NebulaRetroState title = state_with(12u);
        title.in_play = 0u;
        for (int i = 0; i < 50; ++i) session.frame(title);
        CHECK(unlocked(session).empty());
        play(session, server, 4u, 40);
        play(session, server, 12u, 2);
        // 1 only: 3 has no address, 4's chain ends nowhere, 5's place moves.
        CHECK(unlocked(session) == std::vector<std::uint32_t>{1u});
        CHECK(server.awards.size() == 1u && server.awards[0].find("h=0") != std::string::npos);
        CHECK(session.status().unsent == 0u);
        CHECK(Session::unsent_in(folder, "Tester") == 0u);
        session.sign_out(true);
        CHECK(session.status().state == State::SignedOut);
    }
    {
        // Another file in play: a value that is already past the mark earns nothing.
        FakeServer server;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        session.login_token("Tester", "tok123");
        server.answer();
        CHECK(session.status().state == State::Ready);
        play(session, server, 4u, 60, 1u);
        play(session, server, 50u, 100, 2u);
        CHECK(unlocked(session).empty());
    }
    {
        // Offline: the kept set starts the session; the unlock is written before anything is sent.
        FakeServer server;
        server.offline = true;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        session.login_token("Tester", "tok123");
        server.answer();
        CHECK(session.status().state == State::Ready && session.status().offline);
        play(session, server, 4u, 60);
        play(session, server, 12u, 2);
        CHECK(unlocked(session) == std::vector<std::uint32_t>{1u});
        CHECK(session.status().unsent == 1u && Session::unsent_in(folder, "tester") == 1u);
        CHECK(server.awards.empty());
    }  // the game ends here with the unlock not sent
    {
        std::string queue;
        CHECK(galaxy::io::read_file(Session::queue_path(folder, "Tester"), queue) == galaxy::io::ReadResult::Found);
        // Damaged lines beside the good one are passed over.
        CHECK(galaxy::io::write_file_atomically(Session::queue_path(folder, "Tester"),
                                                "rubbish\n9 x y\n0 1 " + std::string(kHash) + "\n" + queue + queue + "7 5 zz\n\x01\x02"));
        FakeServer server;
        server.now += 3600;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        session.login_token("Tester", "tok123");
        server.answer();
        play(session, server, 4u, 60);
        play(session, server, 12u, 60);
        CHECK(server.awards.size() == 1u);  // sent once
        CHECK(server.awards.size() == 1u && server.awards[0].find("o=3600") != std::string::npos);
        CHECK(unlocked(session).empty());  // and not earned again
        CHECK(session.status().unsent == 0u);
    }
    {
        // Expired token.
        FakeServer server;
        server.expired = true;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        session.login_token("Tester", "old");
        server.answer();
        CHECK(session.status().state == State::TokenExpired);
    }
    {
        // Offline with nothing kept for this account; and no hash.
        FakeServer server;
        server.offline = true;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        session.login_token("Nobody", "tok");
        server.answer();
        CHECK(session.status().state == State::NoConnection);
        FakeServer other;
        Session nohash(other, folder, "", "RMGE01");
        other.session = &nohash;
        nohash.login_token("Tester", "tok123");
        other.answer();
        CHECK(nohash.status().state == State::NoDiscHash);
    }
    {
        // Ends with requests still out: nothing is called afterwards.
        FakeServer server;
        Session session(server, folder, kHash, "RMGE01");
        server.session = &session;
        session.login_password("Tester", "secret");
    }
}

void cipher_tests() {
    // RFC 8439 section 2.8.2.
    Key key;
    for (int i = 0; i < 32; ++i) key[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(0x80 + i);
    const Nonce nonce{0x07, 0, 0, 0, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47};
    const std::uint8_t aad[12]{0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7};
    const std::string plain =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    const std::string sealed = seal(key, nonce, aad, plain);
    const std::uint8_t start[16]{0xd3, 0x1a, 0x8d, 0x34, 0x64, 0x8e, 0x60, 0xdb, 0x7b, 0x86, 0xaf, 0xbc, 0x53, 0xef, 0x7e, 0xc2};
    const std::uint8_t tag[16]{0x1a, 0xe1, 0x0b, 0x59, 0x4f, 0x09, 0xe2, 0x6a, 0x7e, 0x90, 0x2e, 0xcb, 0xd0, 0x60, 0x06, 0x91};
    CHECK(sealed.size() == plain.size() + 16u);
    CHECK(std::memcmp(sealed.data(), start, 16) == 0);
    CHECK(std::memcmp(sealed.data() + plain.size(), tag, 16) == 0);
    CHECK(open(key, nonce, aad, sealed) == plain);
    std::string changed = sealed;
    changed[5] ^= 1;
    CHECK(!open(key, nonce, aad, changed));
}

void phone_tests() {
    Key key;
    key.fill(7);
    PhoneTexts texts;
    texts.title = "Sign <in>";
    PhoneSignIn page(key, "192.168.1.5:5000", texts, 1000u);
    CHECK(page.url().rfind("http://192.168.1.5:5000/#k=", 0) == 0 && page.url().size() == 27u + 43u);
    const std::uint32_t phone = 0xc0a80107u;
    const auto get = [](const char* path, const char* host) {
        return std::string("GET ") + path + " HTTP/1.1\r\nHost: " + host + "\r\n\r\n";
    };
    const auto post = [](const std::string& body, const char* more = "") {
        return "POST /signin HTTP/1.1\r\nHost: 192.168.1.5:5000\r\n" + std::string(more) +
               "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    const auto status = [](const std::string& answer) { return answer.substr(9, 3); };
    const std::string home = page.handle(phone, get("/", "192.168.1.5:5000"), 1001u);
    CHECK(status(home) == "200" && home.find("Sign &lt;in&gt;") != std::string::npos);
    CHECK(home.find("Content-Security-Policy: default-src 'none'") != std::string::npos);
    CHECK(home.find("Access-Control") == std::string::npos);
    CHECK(status(page.handle(0x08080808u, get("/", "192.168.1.5:5000"), 1001u)) == "403");
    CHECK(status(page.handle(phone, get("/", "evil.example:5000"), 1001u)) == "421");
    CHECK(status(page.handle(phone, get("/x", "192.168.1.5:5000"), 1001u)) == "404");
    CHECK(status(page.handle(phone, post("abc", "Origin: http://evil.example\r\n"), 1001u)) == "403");

    const std::string aad = "nebula-phone-1";
    const Nonce nonce{1, 2, 3};
    const auto message = [&](const Key& with, const std::string& text) {
        return std::string(reinterpret_cast<const char*>(nonce.data()), nonce.size()) +
               seal(with, nonce, {reinterpret_cast<const std::uint8_t*>(aad.data()), aad.size()}, text);
    };
    Key wrong = key;
    wrong[0] ^= 1;
    CHECK(status(page.handle(phone, post(message(wrong, "a\nb")), 1001u)) == "400");
    CHECK(!page.take() && !page.over(1001u));
    CHECK(status(page.handle(phone, post(message(key, "Tester\nse cret")), 1002u)) == "200");
    CHECK(page.over(1002u));
    CHECK(status(page.handle(phone, post(message(key, "Other\npw")), 1003u)) == "410");  // one sign-in a code
    const auto got = page.take();
    CHECK(got && got->user == "Tester" && got->password == "se cret");
    CHECK(!page.take());

    PhoneSignIn tries(key, "192.168.1.5:5000", texts, 1000u);
    for (unsigned i = 0; i < PhoneSignIn::kTries; ++i) (void)tries.handle(phone, post(message(wrong, "a\nb")), 1001u);
    CHECK(tries.over(1001u) && status(tries.handle(phone, post(message(key, "a\nb")), 1001u)) == "410");
    PhoneSignIn late(key, "192.168.1.5:5000", texts, 1000u);
    CHECK(status(late.handle(phone, post(message(key, "a\nb")), 1000u + PhoneSignIn::kLifeMs)) == "410");

    CHECK(PhoneSignIn::complete("GET / HTTP/1.1\r\n") == 0u);
    CHECK(PhoneSignIn::complete(post("abcd")) == post("abcd").size());
    CHECK(PhoneSignIn::complete(post("abcd").substr(0, post("abcd").size() - 1)) == 0u);
    CHECK(PhoneSignIn::complete("POST / HTTP/1.1\r\nContent-Length: 999999999999\r\n\r\n") == std::string::npos);
    CHECK(PhoneSignIn::complete(std::string(5000, 'a')) == std::string::npos);
    CHECK(PhoneSignIn::private_peer(0x0a000001u) && PhoneSignIn::private_peer(0xac1f0001u) && !PhoneSignIn::private_peer(0xac200001u));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--qr") == 0) {
        const QrCode code = make_qr(argv[2]);
        for (int y = 0; y < code.size; ++y) {
            for (int x = 0; x < code.size; ++x) std::putchar(code.dark(x, y) ? '1' : '0');
            std::putchar('\n');
        }
        return code.size != 0 ? 0 : 1;
    }
    if (argc == 2 && std::strcmp(argv[1], "--serve") == 0) {
        PhoneServer server;
        PhoneTexts texts;
        texts.title = "Sign in";
        texts.sent = "SENT";
        texts.failed = "FAILED";
        texts.expired = "EXPIRED";
        if (!server.start(texts, true)) return 2;
        std::printf("%s\n", server.url().c_str());
        std::fflush(stdout);
        for (int i = 0; i < 200 && server.open(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto got = server.take();
        if (got) std::printf("got %s|%s\n", got->user.c_str(), got->password.c_str());
        return got ? 0 : 1;
    }
    if (argc == 4 && std::strcmp(argv[1], "--tls") == 0) {
        std::string roots;
        std::string answer;
        if (galaxy::io::read_file(argv[3], roots) != galaxy::io::ReadResult::Found) return 2;
        const int status = tls_post("localhost", static_cast<unsigned short>(std::atoi(argv[2])), "/dorequest.php", "r=ping&x=1",
                                    "application/x-www-form-urlencoded", "Nebula/test", roots, answer);
        std::printf("%d %s\n", status, answer.c_str());
        return 0;
    }
    disc_hash_file_tests();
    memory_tests();
    session_tests();
    cipher_tests();
    phone_tests();
    std::string nothing;
    CHECK(https_post("https://example.org/dorequest.php", "r=ping", "a", "b", nothing) == 0);
    CHECK(https_post("http://retroachievements.org/dorequest.php", "r=ping", "a", "b", nothing) == 0);
    CHECK(https_post("https://retroachievements.org.example.org/", "r=ping", "a", "b", nothing) == 0);
    CHECK(make_qr("http://192.168.100.200:65535/#k=abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQ").size == 37);
    CHECK(make_qr(std::string(107, 'a')).size == 0);
    if (failures != 0) {
        std::fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    std::puts("retro achievements: all passed");
    return 0;
}
