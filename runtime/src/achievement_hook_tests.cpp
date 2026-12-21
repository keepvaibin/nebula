// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// achievement_hook.h: the targets it takes, its events' lines, a file and a socket receiving them, the extensions' sink,
// and no event during a benchmark or a test run (dropped) or the HDR calibration (held until it closes).
#include "galaxy/achievement_hook.h"

#include "galaxy/achievements.h"
#include "galaxy/path_text.h"
#include "galaxy/test_temp.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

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
#include <fcntl.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
namespace hook = galaxy::achievement_hook;
namespace ach = galaxy::achievements;
using namespace std::chrono_literals;

int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

std::vector<std::string> lines_of(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    return lines;
}

hook::Quiet g_quiet = hook::Quiet::No;
hook::Quiet quiet_now() { return g_quiet; }

std::vector<std::string> g_heard_unlocked;
std::vector<std::string> g_heard_catalog;

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void close_socket(Socket s) { close(s); }
#endif

// Reads lines from `client` until `count` arrived or two seconds passed.
std::vector<std::string> read_lines(Socket client, std::size_t count) {
    std::vector<std::string> lines;
    std::string pending;
    const auto until = std::chrono::steady_clock::now() + 10s;
    while (lines.size() < count && std::chrono::steady_clock::now() < until) {
        fd_set read{};
        FD_ZERO(&read);
        FD_SET(client, &read);
        timeval wait{0, 100000};
        if (select(static_cast<int>(client) + 1, &read, nullptr, nullptr, &wait) <= 0) continue;
        char buffer[4096];
        const int got = static_cast<int>(recv(client, buffer, sizeof(buffer), 0));
        if (got <= 0) break;
        pending.append(buffer, static_cast<std::size_t>(got));
        for (std::size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
            lines.push_back(pending.substr(0, end));
            pending.erase(0, end + 1u);
        }
    }
    return lines;
}
}  // namespace

int main() {
    // The targets: a file, a pipe, a port on this machine; nothing else, and no other host.
    std::string error;
    expect(hook::parse("jsonl:C:/events.jsonl", error) && hook::parse("jsonl:C:/events.jsonl", error)->where == "C:/events.jsonl",
           "a file");
    expect(hook::parse("pipe:nebula-achievements", error) &&
               hook::parse("pipe:nebula-achievements", error)->transport == hook::Transport::Pipe,
           "a pipe");
    expect(hook::parse("socket:5555", error) && hook::parse("socket:5555", error)->port == 5555u, "a port");
    expect(hook::parse("socket:127.0.0.1:80", error)->port == 80u && hook::parse("socket:localhost:65535", error)->port == 65535u,
           "a port on 127.0.0.1 or localhost");
    expect(!hook::parse("socket:example.com:80", error) && !hook::parse("socket:192.168.1.2:80", error),
           "another host refused");
    expect(!hook::parse("socket:0", error) && !hook::parse("socket:65536", error) && !hook::parse("socket:", error) &&
               !hook::parse("socket:12ab", error),
           "a port out of range refused");
    expect(!hook::parse("", error) && !hook::parse("file:/x", error) && !hook::parse("jsonl:", error) && !hook::parse("pipe:", error),
           "nothing else");
#if defined(_WIN32)
    expect(!hook::parse("pipe:\\\\.\\pipe\\x", error) && !hook::parse("pipe:a/b", error), "a pipe's name, not its path");
#endif

    const std::filesystem::path store = galaxy::test_temp_path("nebula_achievement_hook_test.ini");
    std::filesystem::remove(store);
    ach::set_path_for_tests(store);
    ach::set_unlock_listener(hook::unlocked);

    // The lines.
    {
        const std::string event = hook::unlocked_event("comets", "2026-12-05T10:00:00Z");
        expect(event == "{\"schema\":1,\"event\":\"unlocked\",\"id\":\"comets\",\"group\":\"challenge\",\"name\":\"Comet "
                        "Chaser\",\"mod\":false,\"time\":\"2026-12-05T10:00:00Z\",\"unlocked\":0,\"total\":35}",
               "an unlocked event's line");
        const std::string mod = hook::unlocked_event("mod:example/first", "2026-12-05T10:00:00Z");
        expect(mod.find("\"id\":\"mod:example/first\",\"group\":\"mod\",\"name\":null,\"mod\":true") != std::string::npos,
               "a mod's: its key, no name");
        const std::string catalog = hook::catalog_event();
        expect(catalog.starts_with("{\"schema\":1,\"event\":\"catalog\",\"unlocked\":0,\"total\":35,\"achievements\":[") &&
                   catalog.find('\n') == std::string::npos && catalog.ends_with("]}"),
               "the catalog event: the state file's object on one line");
        expect(hook::unlocked_event("a\"b\\c\n", "t").find("\"id\":\"a\\\"b\\\\c\\u000a\"") != std::string::npos,
               "a key's quotes, backslashes and control bytes escaped");
    }

    // Nowhere to send: not started.
    expect(!hook::start(std::nullopt), "no target and no extension: not started");

    // A file: the catalog first, then each unlock; the extensions' sink hears the same lines.
    const std::filesystem::path file = galaxy::test_temp_path("nebula_achievement_hook_test.jsonl");
    std::filesystem::remove(file);
    hook::set_quiet(quiet_now);
    hook::set_extension_sink({[](const char* line) { g_heard_unlocked.emplace_back(line); },
                              [](const char* line) { g_heard_catalog.emplace_back(line); }});
    expect(hook::start(hook::parse("jsonl:" + galaxy::path_text(file), error)), "started toward a file");
    expect(ach::unlock("comets"), "an unlock");
    expect(hook::drain_for_tests(10s), "sent");
    std::vector<std::string> lines = lines_of(file);
    expect(lines.size() == 2u && lines[0].starts_with("{\"schema\":1,\"event\":\"catalog\"") &&
               lines[1].starts_with("{\"schema\":1,\"event\":\"unlocked\",\"id\":\"comets\"") &&
               lines[1].find("\"unlocked\":1,\"total\":35}") != std::string::npos,
           "the catalog, then the unlock with the count after it");
    expect(g_heard_catalog.size() == 1u && g_heard_unlocked.size() == 1u && g_heard_unlocked[0] == lines[1],
           "the extensions hear the same lines");

    // A benchmark or a test run: dropped. The HDR calibration: held, then sent when it closes.
    g_quiet = hook::Quiet::Drop;
    expect(ach::unlock("lives"), "an unlock in a benchmark");
    expect(hook::drain_for_tests(10s), "handled");
    expect(lines_of(file).size() == 2u && g_heard_unlocked.size() == 1u, "nothing sent in a benchmark or a test run");
    g_quiet = hook::Quiet::Hold;
    expect(ach::unlock("bank"), "an unlock under the HDR calibration");
    expect(hook::drain_for_tests(10s), "held");
    expect(lines_of(file).size() == 2u, "nothing sent while the calibration is up");
    g_quiet = hook::Quiet::No;
    expect(hook::drain_for_tests(10s), "sent after it");
    lines = lines_of(file);
    expect(lines.size() == 3u && lines[2].find("\"id\":\"bank\"") != std::string::npos, "the held unlock sent when it closes");
    hook::stop_for_tests();

    // A socket on this machine, listening only after the start: the start's catalog finds no one (dropped), and the
    // connection the unlock makes gets the catalog first, then the unlock.
#if defined(_WIN32)
    WSADATA data{};
    expect(WSAStartup(MAKEWORD(2, 2), &data) == 0, "winsock");
#endif
    const Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t length = sizeof(address);
    const bool bound = listener != kNoSocket && bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
                       getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == 0;
    expect(bound, "a port on 127.0.0.1");
    if (bound) {
        const unsigned port = ntohs(address.sin_port);
        expect(hook::start(hook::parse("socket:" + std::to_string(port), error)), "started toward the socket");
        expect(hook::drain_for_tests(10s), "the start's catalog handled with no listener");
        expect(listen(listener, 1) == 0, "listening");
        expect(ach::unlock("hidden"), "an unlock");
        const Socket client = accept(listener, nullptr, nullptr);
        expect(client != kNoSocket, "the hook connects");
        if (client != kNoSocket) {
            const std::vector<std::string> got = read_lines(client, 2u);
            expect(got.size() == 2u && got[0].starts_with("{\"schema\":1,\"event\":\"catalog\"") &&
                       got[1].find("\"event\":\"unlocked\",\"id\":\"hidden\"") != std::string::npos,
                   "the catalog, then the unlock, over the socket");
            close_socket(client);
        }
        hook::stop_for_tests();
    }
    if (listener != kNoSocket) close_socket(listener);

    // A file under a name no code page holds (an account named in Japanese, Korean or with an emoji): the catalog is
    // written there, not to a name made from the system's code page (INST-03).
    const std::filesystem::path wide = galaxy::test_temp_path("nebula_hook") / std::filesystem::path(u8"山田_한국어_🎮.jsonl");
    std::filesystem::remove_all(wide.parent_path());
    std::filesystem::create_directories(wide.parent_path());
    expect(hook::start(hook::parse("jsonl:" + galaxy::path_text(wide), error)), "started toward a file of a Unicode name");
    expect(hook::drain_for_tests(10s), "its catalog sent");
    const std::vector<std::string> wide_lines = lines_of(wide);
    expect(wide_lines.size() == 1u && wide_lines[0].starts_with("{\"schema\":1,\"event\":\"catalog\""),
           "the catalog is in the file of that name");
    hook::stop_for_tests();
    std::filesystem::remove_all(wide.parent_path());

    // A listener that stopped reading: the hook's write waits on it, and the game's end (shutdown) still takes no more
    // than its limit: the write is given up at once (INST-03). Before, WriteFile on a synchronous pipe waited for ever and
    // the quit with it.
#if defined(_WIN32)
    const std::string stall_name = "nebula-hook-stall-" + std::to_string(GetCurrentProcessId());
    const std::wstring stall_path = L"\\\\.\\pipe\\" + std::wstring(stall_name.begin(), stall_name.end());
    // No buffer and never read: a write of more than nothing waits for the reader.
    const HANDLE stalled = CreateNamedPipeW(stall_path.c_str(), PIPE_ACCESS_INBOUND, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 0, 0, 0, nullptr);
    expect(stalled != INVALID_HANDLE_VALUE, "a pipe whose reader never reads");
    if (stalled != INVALID_HANDLE_VALUE) {
        expect(hook::start(hook::parse("pipe:" + stall_name, error)), "started toward the pipe");
        std::this_thread::sleep_for(30ms);
        expect(!hook::drain_for_tests(100ms), "the catalog's write waits on the reader");
        const auto before = std::chrono::steady_clock::now();
        const bool ended = hook::shutdown(500ms);
        const auto took = std::chrono::steady_clock::now() - before;
        expect(ended && took < 500ms, "shutdown ends the hook within its limit while the write waits");
        CloseHandle(stalled);
    }
#else
    const std::filesystem::path pipe_path = galaxy::test_temp_path("nebula_hook_stall.pipe");
    std::filesystem::remove(pipe_path);
    expect(mkfifo(pipe_path.c_str(), 0600) == 0, "a named pipe");
    const int reader = open(pipe_path.c_str(), O_RDONLY | O_NONBLOCK);  // open, never read
    expect(reader >= 0, "a reader that never reads");
    expect(hook::start(hook::parse("pipe:" + pipe_path.string(), error)), "started toward the named pipe");
    std::this_thread::sleep_for(30ms);
    const auto before = std::chrono::steady_clock::now();
    const bool ended = hook::shutdown(500ms);
    expect(ended && std::chrono::steady_clock::now() - before < 500ms, "shutdown ends the hook within its limit");
    if (reader >= 0) close(reader);
    std::filesystem::remove(pipe_path);
#endif

    ach::set_unlock_listener(nullptr);
    ach::flush();
    std::filesystem::remove(store);
    std::filesystem::remove(store.parent_path() / std::string(ach::kStateFileName));
    std::filesystem::remove(file);
    if (s_failures == 0) std::printf("achievement hook: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
