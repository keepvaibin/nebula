// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The net services (luma_net.cpp) through their own tables, with a kernel of this test's: a redirect to another server never
// carries the mod's keys and one to the same server does, a dropped body takes its description with it, and a mod's pipe is
// this account's alone. Then the two judgements apart from sockets (galaxy/luma_net_rules.h): the addresses, and header lines.
#include "galaxy/asset_store.h"
#include "galaxy/luma_net_peers.h"
#include "galaxy/luma_net_rules.h"
#include "galaxy/luma_net_service.h"
#include "galaxy/mod_plugins.h"
#include "galaxy/mod_screens.h"
#include "galaxy/mods.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"

#include <luma_net.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <aclapi.h>
#else
#include <arpa/inet.h>
#include <unistd.h>
#endif

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what.c_str());
}

// ---- Addresses and header lines ----

bool is_public(const char* text) {
    in_addr v4{};
    in6_addr v6{};
    if (inet_pton(AF_INET, text, &v4) == 1) return galaxy::luma_net::public_v4(v4);
    if (inet_pton(AF_INET6, text, &v6) == 1) return galaxy::luma_net::public_v6(v6);
    check(false, std::string("the table's ") + text + " is an address");
    return false;
}

void addresses() {
    for (const char* text :
         {"1.1.1.1", "8.8.8.8", "9.255.255.255", "11.0.0.0", "100.63.255.255", "100.128.0.0", "126.0.0.1", "172.15.0.1", "172.32.0.1",
          "192.0.1.0", "192.88.98.1", "192.169.0.1", "198.17.255.255", "198.20.0.0", "223.255.255.255", "2606:4700::1111", "2a00:1450::1",
          "2001:200::1", "::ffff:8.8.8.8", "64:ff9b::808:808", "2002:808:808::1"}) {
        check(is_public(text), std::string(text) + " is public");
    }
    for (const char* text :
         {"0.1.2.3", "10.0.0.1", "100.64.0.1", "127.0.0.1", "169.254.1.1", "172.16.0.1", "172.31.255.255", "192.0.0.1", "192.0.0.171",
          "192.0.2.1", "192.88.99.1", "192.168.1.1", "198.18.0.1", "198.19.255.255", "198.51.100.1", "203.0.113.1", "224.0.0.1", "240.0.0.1",
          "255.255.255.255", "::", "::1", "::7f00:1", "fe80::1", "fec0::1", "fc00::1", "ff02::1", "2001::1", "2001:db8::1", "3fff::1",
          "::ffff:192.168.1.1", "64:ff9b::c0a8:101", "64:ff9b::7f00:1", "64:ff9b:1::808:808", "2002:c0a8:101::1", "2002:7f00:1::1",
          "100::1"}) {
        check(!is_public(text), std::string(text) + " is not public");
    }
}

constexpr std::string_view kLines =
    "Authorization: Bearer secret\r\nCOOKIE: a=b\r\nProxy-Authorization: x\r\nX-Api-Key: k\r\nAccept: text/plain\r\n"
    "Content-Type: application/json\r\nContent-Encoding: gzip\r\nuser-agent: Mod\r\n";

void lines() {
    using galaxy::luma_net::headers_after_redirect;
    check(headers_after_redirect(kLines, false, false) == kLines, "the same place and the body kept: every header");
    check(headers_after_redirect(kLines, true, false) ==
              "Accept: text/plain\r\nContent-Type: application/json\r\nContent-Encoding: gzip\r\nuser-agent: Mod\r\n",
          "another place: the known harmless headers alone");
    check(headers_after_redirect(kLines, false, true) ==
              "Authorization: Bearer secret\r\nCOOKIE: a=b\r\nProxy-Authorization: x\r\nX-Api-Key: k\r\nAccept: text/plain\r\nuser-agent: Mod\r\n",
          "the body dropped: not what described it");
    check(headers_after_redirect("", true, true).empty(), "no headers");
}

// ---- The kernel ----

std::mutex g_posted_lock;
std::vector<LumaEventNode*> g_posted;

const LumaServiceKernel& kernel() {
    static const LumaServiceKernel k = [] {
        LumaServiceKernel out{};
        out.size = sizeof(out);
        out.mod_id = [](const LumaMod*) { return "net-tests"; };
        out.mod_order = [](const LumaMod*) -> std::int32_t { return 0; };
        out.granted = [](const LumaMod*, const char*) -> std::int32_t { return 1; };
        out.mod_live = [](const LumaMod*) -> std::int32_t { return 1; };
        out.game_thread = []() -> std::int32_t { return 1; };
        out.report = [](const LumaMod*, const char* where, std::uint32_t code, const char* const*, std::uint32_t) {
            std::printf("  (report %u at %s)\n", code, where);
        };
        out.post = [](LumaEventNode* node) -> std::int32_t {
            const std::lock_guard lock(g_posted_lock);
            if (node->state == 0u) {
                node->state = 1u;
                g_posted.push_back(node);
            }
            return LUMA_OK;
        };
        out.call = [](const LumaMod*, const char*, LumaEventFn fn, void* user, const LumaEvent* event) -> std::int32_t {
            fn(user, event);
            return LUMA_OK;
        };
        out.unknown_mod = [](const char*) {};
        out.copy_in = [](const LumaMod*, void* dest, const void* source, std::uint64_t size) -> std::int32_t {
            std::memcpy(dest, source, static_cast<std::size_t>(size));
            return LUMA_OK;
        };
        out.copy_out = out.copy_in;
        out.copy_text = [](const LumaMod*, const char* text, char* to, std::uint64_t cap, std::uint64_t* length) -> std::int32_t {
            const std::size_t size = ::strnlen(text, static_cast<std::size_t>(cap));
            const bool whole = size < cap;
            const std::size_t give = whole ? size : static_cast<std::size_t>(cap) - 1u;
            std::memcpy(to, text, give);
            to[give] = '\0';
            if (length != nullptr) *length = give;
            return whole ? LUMA_OK : LUMA_E_TOO_LARGE;
        };
        out.mod_code = [](const LumaMod*, const void*) -> std::int32_t { return 1; };
        return out;
    }();
    return k;
}

// A frame's start: every posted node given.
void frame() {
    std::vector<LumaEventNode*> now;
    {
        const std::lock_guard lock(g_posted_lock);
        now.swap(g_posted);
        for (LumaEventNode* node : now) node->state = 0u;
    }
    for (LumaEventNode* node : now) node->deliver(node);
}

const LumaMod* const kMod = reinterpret_cast<const LumaMod*>(&g_posted_lock);  // never read: the kernel above knows one mod
const LumaNetLocalService* g_net = nullptr;

struct Seen {
    std::vector<LumaEvent> events;
};
void on_event(void* user, const LumaEvent* event) {
    static_cast<Seen*>(user)->events.push_back(*event);
    if (event->kind == LUMA_NET_EVENT_DATA) {  // DONE comes once the body is taken
        char bytes[256];
        while (g_net->take(kMod, event->handle, bytes, sizeof(bytes)) > 0) {
        }
    }
}
const LumaEvent* of_kind(const Seen& seen, std::uint32_t kind) {
    for (const LumaEvent& event : seen.events)
        if (event.kind == kind) return &event;
    return nullptr;
}

// ---- Two small servers ----

#if defined(_WIN32)
using Sock = SOCKET;
constexpr Sock kNone = INVALID_SOCKET;
void end(Sock s) { closesocket(s); }
#else
using Sock = int;
constexpr Sock kNone = -1;
void end(Sock s) { ::close(s); }
#endif

// Answers each connection with `answer(request's path)` and keeps what was asked.
class Server {
public:
    Server() {
        listen_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(at);
        const bool up = ::bind(listen_, reinterpret_cast<const sockaddr*>(&at), sizeof(at)) == 0 && ::listen(listen_, 8) == 0 &&
                        ::getsockname(listen_, reinterpret_cast<sockaddr*>(&at), &size) == 0;
        check(up, "a test server listens");
        port = ntohs(at.sin_port);
        thread_ = std::thread([this] { run(); });
    }
    ~Server() {
        stop_ = true;
        const Sock wake = ::socket(AF_INET, SOCK_STREAM, 0);  // ends the accept that waits
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        at.sin_port = htons(port);
        ::connect(wake, reinterpret_cast<const sockaddr*>(&at), sizeof(at));
        end(wake);
        thread_.join();
        end(listen_);
    }
    void say(std::string path, std::string answer) {
        const std::lock_guard lock(lock_);
        answers_.emplace_back(std::move(path), std::move(answer));
    }
    std::string asked(std::string_view path) {
        const std::lock_guard lock(lock_);
        for (const std::string& request : asked_) {
            const std::size_t space = request.find(' ');
            if (space != std::string::npos && std::string_view(request).substr(space + 1u).starts_with(std::string(path) + " ")) return request;
        }
        return {};
    }
    std::uint16_t port = 0;

private:
    void run() {
        for (;;) {
            const Sock s = ::accept(listen_, nullptr, nullptr);
            if (stop_ || s == kNone) {
                if (s != kNone) end(s);
                return;
            }
            std::string request;
            char piece[4096];
            std::size_t whole = std::string::npos;
            for (;;) {
                const std::size_t head = request.find("\r\n\r\n");
                if (head != std::string::npos && whole == std::string::npos) {
                    const std::size_t length = request.find("Content-Length: ");
                    whole = head + 4u + (length < head ? static_cast<std::size_t>(std::stoul(request.substr(length + 16u))) : 0u);
                }
                if (whole != std::string::npos && request.size() >= whole) break;
                const auto got = ::recv(s, piece, sizeof(piece), 0);
                if (got <= 0) break;
                request.append(piece, static_cast<std::size_t>(got));
            }
            const std::size_t space = request.find(' ');
            const std::string path = space == std::string::npos ? "" : request.substr(space + 1u, request.find(' ', space + 1u) - space - 1u);
            std::string answer = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
            {
                const std::lock_guard lock(lock_);
                asked_.push_back(request);
                for (const auto& [where, what] : answers_)
                    if (where == path) answer = what;
            }
            ::send(s, answer.data(), static_cast<int>(answer.size()), 0);
            end(s);
        }
    }
    Sock listen_ = kNone;
    std::atomic_bool stop_{false};
    std::mutex lock_;
    std::vector<std::pair<std::string, std::string>> answers_;
    std::vector<std::string> asked_;
    std::thread thread_;
};

std::string redirect(const char* status, const std::string& to) {
    return std::string("HTTP/1.1 ") + status + "\r\nLocation: " + to + "\r\nContent-Length: 0\r\n\r\n";
}

bool ask(const LumaNetLocalService& net, const char* method, const std::string& url) {
    const LumaNetHeader headers[] = {{"Authorization", "Bearer secret-token"}, {"Cookie", "session=secret-cookie"}, {"X-Api-Key", "secret-key"},
                                     {"Accept", "text/plain"},                  {"Content-Type", "application/json"}};
    LumaNetHttpRequest request{};
    request.size = sizeof(request);
    request.timeout_ms = 20000u;
    request.method = method;
    request.url = url.c_str();
    request.headers = headers;
    request.header_count = 5u;
    const bool body = std::string_view(method) == "POST";
    request.body = body ? "{}" : nullptr;
    request.body_bytes = body ? 2u : 0u;
    Seen seen;
    LumaHandle handle = 0;
    const std::int32_t status = net.http(kMod, &request, on_event, &seen, &handle);
    if (status != LUMA_PENDING) {
        check(false, "http answers LUMA_PENDING, not " + std::to_string(status));
        return false;
    }
    (void)galaxy::test_wait(
        [&] {
            frame();
            return of_kind(seen, LUMA_NET_EVENT_DONE) != nullptr || of_kind(seen, LUMA_NET_EVENT_ERROR) != nullptr;
        },
        std::chrono::milliseconds(5));
    const LumaEvent* headers_event = of_kind(seen, LUMA_NET_EVENT_HEADERS);
    return of_kind(seen, LUMA_NET_EVENT_DONE) != nullptr && headers_event != nullptr && headers_event->value == 200u;
}

void redirects(const LumaNetLocalService& net) {
    Server a;
    Server b;
    const std::string at_a = "http://127.0.0.1:" + std::to_string(a.port);
    const std::string at_b = "http://127.0.0.1:" + std::to_string(b.port);
    a.say("/same", redirect("302 Found", "/here"));
    a.say("/other", redirect("302 Found", at_b + "/there"));
    a.say("/kept", redirect("307 Temporary Redirect", at_b + "/kept-there"));
    a.say("/away", redirect("302 Found", at_b + "/back"));
    b.say("/back", redirect("302 Found", at_a + "/home"));

    check(ask(net, "GET", at_a + "/same"), "a redirect to the same server is followed");
    check(a.asked("/here").find("secret-token") != std::string::npos && a.asked("/here").find("secret-cookie") != std::string::npos &&
              a.asked("/here").find("secret-key") != std::string::npos,
          "the same server gets every header again");

    check(ask(net, "GET", at_a + "/other"), "a redirect to another port is followed");
    const std::string there = b.asked("/there");
    check(!there.empty() && there.find("secret") == std::string::npos, "the other server sees no key of the mod's");
    check(there.find("Accept: text/plain") != std::string::npos, "it does see the harmless ones");

    check(ask(net, "POST", at_a + "/same"), "a POST redirected with 302");
    check(ask(net, "POST", at_a + "/other"), "a POST redirected with 302 to another server");
    {
        Server c;
        a.say("/get", redirect("303 See Other", "http://127.0.0.1:" + std::to_string(c.port) + "/got"));
        check(ask(net, "POST", at_a + "/get"), "a POST redirected with 303");
        const std::string got = c.asked("/got");
        check(got.starts_with("GET ") && got.find("Content-Type") == std::string::npos && got.find("secret") == std::string::npos,
              "becomes a GET that describes no body");
    }
    check(ask(net, "POST", at_a + "/kept"), "a POST redirected with 307");
    const std::string kept = b.asked("/kept-there");
    check(kept.starts_with("POST ") && kept.ends_with("\r\n\r\n{}") && kept.find("Content-Type: application/json") != std::string::npos &&
              kept.find("secret") == std::string::npos,
          "keeps its body and the body's type, and no key");

    check(ask(net, "GET", at_a + "/away"), "away and back again");
    check(!a.asked("/home").empty() && a.asked("/home").find("secret") == std::string::npos, "a key once dropped does not come back");
}

#if defined(_WIN32)
void pipe_rights(const LumaNetLocalService& net) {
    Seen seen;
    LumaHandle listener = 0;
    const std::string name = "rights-" + std::to_string(GetCurrentProcessId());
    check(net.ipc_listen(kMod, name.c_str(), on_event, &seen, &listener) == LUMA_OK, "a mod listens on its pipe");
    const std::wstring path = L"\\\\.\\pipe\\nebula.net-tests." + std::wstring(name.begin(), name.end());
    HANDLE pipe = INVALID_HANDLE_VALUE;
    (void)galaxy::test_wait(
        [&] {
            pipe = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | READ_CONTROL, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            return pipe != INVALID_HANDLE_VALUE;
        },
        std::chrono::milliseconds(5));
    check(pipe != INVALID_HANDLE_VALUE, "this account's program connects");
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const bool read = GetSecurityInfo(pipe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &descriptor) == ERROR_SUCCESS;
    ACL_SIZE_INFORMATION size{};
    void* entry = nullptr;
    const bool one = read && list != nullptr && GetAclInformation(list, &size, sizeof(size), AclSizeInformation) && size.AceCount == 1u &&
                     GetAce(list, 0u, &entry);
    check(one, "the pipe's rights have one entry (" + std::to_string(size.AceCount) + ")");
    HANDLE token = nullptr;
    alignas(8) unsigned char user[256] = {};
    DWORD bytes = 0;
    const bool who = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) && GetTokenInformation(token, TokenUser, user, sizeof(user), &bytes);
    check(one && who && EqualSid(&static_cast<ACCESS_ALLOWED_ACE*>(entry)->SidStart, reinterpret_cast<TOKEN_USER*>(user)->User.Sid),
          "and it is this account's");
    if (token != nullptr) CloseHandle(token);
    if (descriptor != nullptr) LocalFree(descriptor);
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    check(net.close(kMod, listener) == LUMA_OK, "the listener closes");
}
#endif

// ---- The certificates a mod's permission names ----

std::vector<std::string> g_lines;

// The mod net-tests with net.internet and one certificate, as the session starts with it. `swap`: another certificate is put
// in its place between the list the player answered and the mod's start.
bool trusts_its_root(const LumaServiceProvider& provider, bool swap) {
    namespace fs = std::filesystem;
    const fs::path root = galaxy::test_temp_path("nebula_net_roots");
    const fs::path mod = root / "mods" / "net-tests";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(mod / "certs", error);
    std::ofstream(mod / "luma.json", std::ios::binary)
        << R"({"format":"1.0","id":"net-tests","name":"Net","version":"1.0.0","game":{"id":"RMG"},"permissions":[)"
        << R"({"name":"net.internet","why":"x","hosts":["example.org"],"roots":["certs/root.pem"]}]})";
    const fs::path certificates = NET_CERTIFICATES;
    fs::copy_file(certificates / "root.pem", mod / "certs" / "root.pem", error);
    check(!error, "the test's certificate is there");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const galaxy::assets::AssetStore store;
    (void)galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    const auto session = galaxy::mods::session_mods().started_with;
    check(session.size() == 1u && session[0].luma != nullptr && session[0].root_hashes.size() == 1u, "the session has the mod and its certificate's hash");
    if (swap) fs::copy_file(certificates / "stranger.pem", mod / "certs" / "root.pem", fs::copy_options::overwrite_existing, error);
    g_lines.clear();
    provider.mod_begin(provider.user, kMod);
    bool refused = false;
    for (const std::string& line : g_lines) refused = refused || line.find("certs/root.pem is missing, was changed") != std::string::npos;
    provider.mod_gone(provider.user, kMod);
    frame();
    provider.mod_end(provider.user, kMod);
    fs::remove_all(root, error);
    return !refused;
}

// ---- net 1.5: what a mod may send to players over the internet (galaxy/luma_net_peers.h) ----

sockaddr_storage at(const char* ip, std::uint16_t port) {
    sockaddr_storage out{};
    auto& v4 = reinterpret_cast<sockaddr_in&>(out);
    v4.sin_family = AF_INET;
    v4.sin_port = htons(port);
    check(inet_pton(AF_INET, ip, &v4.sin_addr) == 1, "the table's address");
    return out;
}

void budgets() {
    using galaxy::luma_net::Send;
    using galaxy::luma_net::UdpBudget;
    {
        UdpBudget b;
        const sockaddr_storage peer = at("8.8.4.4", 1000);
        check(b.to_peer(peer, 513, 0) == Send::TooLarge, "513 bytes to a peer that never answered are too many");
        int sent = 0;
        while (sent < 100 && b.to_peer(peer, 100, 0) == Send::Ok) ++sent;
        check(sent == 10, "10 datagrams a second to a silent peer (" + std::to_string(sent) + ")");
        check(b.to_peer(at("8.8.4.4", 2000), 100, 0) == Send::Busy, "another port of that address is the same peer");
        check(b.to_peer(peer, 100, 1000) == Send::Ok, "and again a second later");
        b.heard(at("8.8.4.4", 1000));
        int answered = 0;
        while (answered < 100 && b.to_peer(peer, 1000, 3000) == Send::Ok) ++answered;
        check(answered == 100, "a peer that answered takes large and many datagrams");
    }
    {
        UdpBudget b;
        int peers = 0;
        char ip[32];
        for (; peers < 100; ++peers) {
            std::snprintf(ip, sizeof(ip), "9.9.9.%d", peers);
            if (b.to_peer(at(ip, 1), 10, static_cast<std::uint64_t>(peers) * 100u) != Send::Ok) break;
        }
        check(peers == 16, "16 new silent peers a minute (" + std::to_string(peers) + ")");
        check(b.to_peer(at("9.9.8.8", 1), 10, 59000) == Send::Busy, "no 17th inside the minute");
        check(b.to_peer(at("9.9.8.8", 1), 10, 60100) == Send::Ok, "one more when the first is a minute old");
    }
    {
        UdpBudget b;
        for (int i = 0; i < 8; ++i) {
            char ip[32];
            std::snprintf(ip, sizeof(ip), "9.9.7.%d", i);
            (void)b.to_peer(at(ip, 1), 10, 0);
        }
        int all = 8;
        for (int i = 0; i < 100; ++i) {
            char ip[32];
            std::snprintf(ip, sizeof(ip), "9.9.7.%d", i % 8);
            if (b.to_peer(at(ip, 1), 10, 0) == Send::Ok) ++all;
        }
        check(all == 40, "40 datagrams a second to all silent peers (" + std::to_string(all) + ")");
    }
    {
        UdpBudget b;
        std::uint64_t bytes = 0;
        while (bytes < (1u << 20u) && b.tied(1024, 0)) bytes += 1024;
        check(bytes == 512u * 1024u, "512 KiB a second in all (" + std::to_string(bytes) + ")");
    }
    {
        UdpBudget b;
        int peers = 0;
        std::uint64_t now = 0;
        char ip[32];
        for (; peers < 300; ++peers) {
            std::snprintf(ip, sizeof(ip), "9.%d.%d.1", peers / 200, peers % 200);
            now += 4000;
            if (b.to_peer(at(ip, 1), 10, now) != Send::Ok) break;
        }
        check(peers == 256, "256 peer addresses in a mod's life (" + std::to_string(peers) + ")");
    }
}

// ---- net 1.5 through the services ----

const LumaNetInternetService* g_inet = nullptr;

struct Datagrams {
    struct One {
        std::string bytes;
        std::string from;
        std::uint16_t port;
    };
    std::vector<One> got;
    bool local = true;  // which service's socket
};
void on_datagram(void* user, const LumaEvent* event) {
    if (event->kind != LUMA_NET_EVENT_DATAGRAM) return;
    Datagrams& d = *static_cast<Datagrams*>(user);
    for (;;) {
        char bytes[2048];
        LumaNetPeer from{};
        const std::int64_t n = d.local ? g_net->take_datagram(kMod, event->handle, bytes, sizeof(bytes), &from)
                                       : g_inet->take_datagram(kMod, event->handle, bytes, sizeof(bytes), &from);
        if (n < 0) break;
        d.got.push_back({std::string(bytes, static_cast<std::size_t>(n)), from.host, from.port});
    }
}

bool wait_frames(const std::function<bool()>& done, int milliseconds = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    for (;;) {
        frame();
        if (done()) return true;
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// A peer of the test's own on a loopback address of its own, standing for a player elsewhere.
struct Peer {
    Sock s = kNone;
    std::uint16_t port = 0;
    std::string ip;
    explicit Peer(const char* address, std::uint16_t want = 0) : ip(address) {
        s = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_storage here = at(address, want);
        socklen_t size = sizeof(sockaddr_in);
        const bool up = ::bind(s, reinterpret_cast<const sockaddr*>(&here), size) == 0 &&
                        ::getsockname(s, reinterpret_cast<sockaddr*>(&here), &size) == 0;
        if (up) port = ntohs(reinterpret_cast<sockaddr_in&>(here).sin_port);
#if defined(_WIN32)
        const DWORD wait = 700;
#else
        const timeval wait{0, 700000};
#endif
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
    }
    ~Peer() { end(s); }
    void send(const char* text, const char* to, std::uint16_t to_port) const {
        const sockaddr_storage there = at(to, to_port);
        ::sendto(s, text, static_cast<int>(std::strlen(text)), 0, reinterpret_cast<const sockaddr*>(&there),
                 sizeof(sockaddr_in));
    }
    std::string receive(std::uint16_t* from_port = nullptr) const {
        char bytes[2048];
        sockaddr_storage from{};
        socklen_t size = sizeof(from);
        const auto n = ::recvfrom(s, bytes, sizeof(bytes), 0, reinterpret_cast<sockaddr*>(&from), &size);
        if (n < 0) return {};
        if (from_port != nullptr) *from_port = ntohs(reinterpret_cast<sockaddr_in&>(from).sin_port);
        return std::string(bytes, static_cast<std::size_t>(n));
    }
};

bool loopback_is_public(const void* address) {
    const sockaddr_storage& a = *static_cast<const sockaddr_storage*>(address);
    return a.ss_family == AF_INET && (ntohl(reinterpret_cast<const sockaddr_in&>(a).sin_addr.s_addr) >> 24u) == 127u;
}

void internet_udp() {
    Datagrams d;
    d.local = false;
    LumaHandle socket = 0;
    check(g_inet->udp_open(kMod, 0, 1, on_datagram, &d, &socket) == LUMA_E_ARGUMENT, "net.internet udp_open: local_network 1 refused");
    check(g_inet->udp_open(kMod, 0, 0, on_datagram, &d, &socket) == LUMA_OK, "net.internet udp_open gives a socket");
    std::uint16_t port = 0;
    check(g_inet->port(kMod, socket, &port) == LUMA_OK && port != 0, "and its port");
    for (const char* host : {"127.0.0.1", "10.0.0.1", "192.168.1.1", "169.254.1.1", "224.0.0.1", "255.255.255.255", "::1",
                             "fe80::1", "::ffff:127.0.0.1"}) {
        check(g_inet->send_to(kMod, socket, host, 9, "x", 1) == LUMA_E_DENIED, std::string("send_to ") + host + " is refused");
    }
    check(g_inet->send_to(kMod, socket, "example.org", 9, "x", 1) == LUMA_E_DENIED, "a name luma.json does not name is refused");

    // The made-up players: loopback addresses that count as public from here on.
    galaxy::luma_net::detail::set_public_for_tests(loopback_is_public);
#if !defined(__APPLE__)  // one loopback address only there
    {
        // The other player behind a symmetric NAT: one port toward the meeting server, another toward us, and it lets in
        // only what comes from where it has sent. We know the first port alone.
        const Peer told("127.0.0.2");       // what the meeting server saw
        const Peer mapped("127.0.0.2");     // the NAT's port toward us
        const Peer stranger("127.0.0.3");   // someone we never send to
        stranger.send("unasked", "127.0.0.1", port);
        mapped.send("early", "127.0.0.1", port);
        (void)wait_frames([&] { return false; }, 300);
        check(d.got.empty(), "nothing is heard from an address the socket has not sent to");
        check(g_inet->send_to(kMod, socket, "127.0.0.2", told.port, "punch", 5) == LUMA_OK, "a probe to the port we were told");
        check(told.receive() == "punch", "it leaves (the symmetric NAT drops it there)");
        mapped.send("hello", "127.0.0.1", port);
        stranger.send("unasked", "127.0.0.1", port);
        check(wait_frames([&] { return !d.got.empty(); }) && d.got[0].bytes == "hello" && d.got[0].port == mapped.port &&
                  d.got[0].from == "127.0.0.2",
              "the peer's datagram from its other port is heard: the hole is punched");
        check(d.got.size() == 1u, "and only it");
        check(g_inet->send_to(kMod, socket, "127.0.0.2", mapped.port, "back", 4) == LUMA_OK && mapped.receive() == "back",
              "the answer goes to the port it came from");
        const std::string large(1200, 'a');
        check(g_inet->send_to(kMod, socket, "127.0.0.2", mapped.port, large.data(), large.size()) == LUMA_OK,
              "a large datagram to the peer that answered");
        check(mapped.receive().size() == 1200u, "arrives");
        check(g_inet->send_to(kMod, socket, "127.0.0.2", told.port, large.data(), large.size()) == LUMA_E_TOO_LARGE,
              "not to a port it never answered from");
    }
    {
        // A cone NAT the other side: one port for everything; it answers from where we send.
        const Peer cone("127.0.0.4");
        d.got.clear();
        check(g_inet->send_to(kMod, socket, "127.0.0.4", cone.port, "punch", 5) == LUMA_OK, "a probe to a cone peer");
        std::uint16_t from = 0;
        check(cone.receive(&from) == "punch" && from == port, "from the socket's own port");
        cone.send("pong", "127.0.0.1", from);
        check(wait_frames([&] { return !d.got.empty(); }) && d.got[0].bytes == "pong", "its answer is heard");
        int busy = 0;
        for (int i = 0; i < 40; i++) busy += g_inet->send_to(kMod, socket, "127.0.0.5", 9, "x", 1) == LUMA_E_BUSY ? 1 : 0;
        check(busy >= 28, "datagrams to a silent address are held to a few a second (" + std::to_string(busy) + ")");
    }
#endif
    galaxy::luma_net::detail::set_public_for_tests(nullptr);
    check(g_inet->close(kMod, socket) == LUMA_OK, "the socket closes");
}

// A meeting server named in luma.json ("localhost" here): send_to by name looks it up first; and a mod taken out while
// a datagram still waits for its name's address takes the datagram with it.
void by_name(const LumaServiceProvider& provider) {
    namespace fs = std::filesystem;
    const fs::path root = galaxy::test_temp_path("nebula_net_names");
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root / "mods" / "net-tests", error);
    std::ofstream(root / "mods" / "net-tests" / "luma.json", std::ios::binary)
        << R"({"format":"1.0","id":"net-tests","name":"Net","version":"1.0.0","game":{"id":"RMG"},"permissions":[)"
        << R"({"name":"net.internet","why":"x","hosts":["localhost"]}]})";
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const galaxy::assets::AssetStore store;
    (void)galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    galaxy::luma_net::detail::set_public_for_tests(loopback_is_public);
    const auto once = [&](bool gone_at_once) {
        provider.mod_begin(provider.user, kMod);
        Datagrams d;
        d.local = false;
        LumaHandle socket = 0;
        const Peer server("127.0.0.1");
        bool ok = g_inet->udp_open(kMod, 0, 0, on_datagram, &d, &socket) == LUMA_OK &&
                  g_inet->send_to(kMod, socket, "LocalHost", server.port, "where", 5) == LUMA_OK;
        if (!gone_at_once) {
            std::uint16_t from = 0;
            ok = ok && server.receive(&from) == "where";
            server.send("here", "127.0.0.1", from);
            ok = ok && wait_frames([&] { return !d.got.empty(); }) && d.got[0].bytes == "here";
            std::string large(600, 'a');
            ok = ok && g_inet->send_to(kMod, socket, "localhost", server.port, large.data(), large.size()) == LUMA_OK &&
                 server.receive().size() == 600u;
        }
        provider.mod_gone(provider.user, kMod);
        frame();
        provider.mod_end(provider.user, kMod);
        return ok;
    };
    check(once(false), "a named meeting server is reached and heard, and takes large datagrams once it answered");
    bool all = true;
    for (int i = 0; i < 200; ++i) all = once(true) && all;
    check(all, "200 mods taken out with a datagram on its way to a name: the game goes on");
    galaxy::luma_net::detail::set_public_for_tests(nullptr);
    fs::remove_all(root, error);
}

// ---- request_host ----

std::string g_asked_host;
std::string g_asked_why;
std::function<void(std::int32_t)> g_answer;
int g_questions = 0;

const galaxy::mods::ScreenHooks kHooks = {
    [] { return false; },
    nullptr,
    nullptr,
    nullptr,
    [](std::string_view) { g_answer = nullptr; },
    [](std::string_view, std::string_view host, std::string_view why, std::function<void(std::int32_t)> done) -> std::int32_t {
        g_asked_host = host;
        g_asked_why = why;
        g_answer = std::move(done);
        ++g_questions;
        return LUMA_PENDING;
    },
};

void request_host() {
    Seen seen;
    const auto ask = [&](const char* host, const char* why) { return g_inet->request_host(kMod, host, why, on_event, &seen); };
    check(ask("8.8.8.8", "Play") == LUMA_E_ABSENT, "without a menu there is nobody to ask");
    galaxy::mods::set_screen_hooks(&kHooks);
    for (const char* host : {"*", "*.example.org", "a b", "http://example.org", "", "example.org:80"}) {
        check(ask(host, "Play") == LUMA_E_ARGUMENT, std::string("not a host: ") + host);
    }
    check(ask("example.org", "") == LUMA_E_ARGUMENT, "no reason: refused");
    check(ask("example.org", std::string(201, 'a').c_str()) == LUMA_E_ARGUMENT, "201 bytes of reason: refused");
    check(ask("example.org", "a\nb") == LUMA_E_ARGUMENT, "a line end in the reason: refused");
    check(ask("example.org", "a \xE2\x80\xAE b") == LUMA_E_ARGUMENT, "a reason that turns the text around: refused");
    for (const char* host : {"localhost", "127.0.0.1", "192.168.1.5", "::1", "printer", "nas.local"}) {
        check(ask(host, "Play") == LUMA_E_DENIED, std::string("this network is net.local's: ") + host);
    }
    check(g_questions == 0, "and none of that asked the player");

    check(ask("Play.Example.org.", "Join my friends") == LUMA_PENDING, "a server asks the player");
    check(g_asked_host == "play.example.org" && g_asked_why == "Join my friends", "the host as contacted, the reason as given");
    check(ask("other.example.org", "Play") == LUMA_E_BUSY, "one question at a time");
    g_answer(LUMA_OK);
    check(wait_frames([&] { return of_kind(seen, LUMA_NET_EVENT_HOST) != nullptr; }) &&
              of_kind(seen, LUMA_NET_EVENT_HOST)->status == LUMA_OK,
          "ALLOW: a HOST event with LUMA_OK");
    LumaHandle connection = 0;
    check(g_inet->tcp_connect(kMod, "play.example.org", 443, on_event, &seen, &connection) == LUMA_PENDING,
          "and the mod may connect to it");
    (void)g_inet->close(kMod, connection);
    check(ask("play.example.org", "Play") == LUMA_PENDING && g_questions == 1, "an allowed server is not asked again");
    check(g_inet->tcp_connect(kMod, "other.example.org", 443, on_event, &seen, &connection) == LUMA_E_DENIED,
          "no other server with it");

    const auto refuse = [&](const char* host) {
        frame();  // what is on its way first
        seen.events.clear();
        check(ask(host, "Play") == LUMA_PENDING, std::string("asks for ") + host);
        g_answer(LUMA_E_DENIED);
        check(wait_frames([&] { return of_kind(seen, LUMA_NET_EVENT_HOST) != nullptr; }) &&
                  of_kind(seen, LUMA_NET_EVENT_HOST)->status == LUMA_E_DENIED,
              "NOT NOW: a HOST event with LUMA_E_DENIED");
    };
    refuse("no.example.org");
    const int before = g_questions;
    check(ask("no.example.org", "Please") == LUMA_E_DENIED && g_questions == before, "a refused server is not asked again");
    check(g_inet->tcp_connect(kMod, "no.example.org", 443, on_event, &seen, &connection) == LUMA_E_DENIED, "and stays closed");
    refuse("two.example.org");
    refuse("three.example.org");
    check(ask("four.example.org", "Play") == LUMA_E_DENIED && g_questions == before + 2,
          "after three refusals the mod asks no more");
    galaxy::mods::set_screen_hooks(nullptr);
}

// ---- 64 sockets, broadcast and WebSocket headers ----

void sockets_most(const LumaNetLocalService& net) {
    std::vector<LumaHandle> open;
    Seen seen;
    LumaHandle handle = 0;
    std::int32_t status = LUMA_OK;
    while (open.size() < 80u && (status = net.udp_open(kMod, 0, 0, on_event, &seen, &handle)) == LUMA_OK) open.push_back(handle);
    check(open.size() == 64u && status == LUMA_E_LIMIT, "64 sockets, then LIMIT (" + std::to_string(open.size()) + ")");
    for (const LumaHandle one : open) (void)net.close(kMod, one);
    (void)wait_frames([] { return false; }, 100);
}

void discovery(const LumaNetLocalService& net) {
    Datagrams a;
    Datagrams b;
    LumaHandle sender = 0;
    LumaHandle listener = 0;
    LumaHandle here_only = 0;
    check(net.udp_open(kMod, 0, 1, on_datagram, &a, &sender) == LUMA_OK &&
              net.udp_open(kMod, 0, 1, on_datagram, &b, &listener) == LUMA_OK &&
              net.udp_open(kMod, 0, 0, on_datagram, &a, &here_only) == LUMA_OK,
          "two sockets of the local network and one of this machine");
    std::uint16_t port = 0;
    check(net.port(kMod, listener, &port) == LUMA_OK, "the listener's port");
    check(net.send_to(kMod, sender, "255.255.255.255", port, "anyone?", 7) == LUMA_OK, "send_to the broadcast address");
    check(wait_frames([&] { return !b.got.empty(); }) && b.got[0].bytes == "anyone?", "the other socket hears it");
    check(net.send_to(kMod, here_only, "255.255.255.255", port, "x", 1) == LUMA_E_ARGUMENT,
          "not from a socket of this machine alone");
    check(net.udp_join(kMod, listener, "8.8.8.8") == LUMA_E_ARGUMENT, "udp_join: not a multicast address");
    check(net.udp_join(kMod, here_only, "239.255.77.77") == LUMA_E_HANDLE, "udp_join: not a socket of this machine alone");
    check(net.udp_join(kMod, listener, "239.255.77.77") == LUMA_OK, "udp_join a group");
    b.got.clear();
    check(net.send_to(kMod, sender, "239.255.77.77", port, "group?", 6) == LUMA_OK &&
              wait_frames([&] { return !b.got.empty(); }) && b.got[0].bytes == "group?",
          "the group's datagram arrives");
    for (const LumaHandle one : {sender, listener, here_only}) (void)net.close(kMod, one);
}

void ws_headers(const LumaNetLocalService& net) {
    Server server;
    const std::string url = "ws://127.0.0.1:" + std::to_string(server.port) + "/ws";
    Seen seen;
    LumaHandle handle = 0;
    LumaNetWsRequest request{};
    request.size = sizeof(request);
    request.url = url.c_str();
    const LumaNetHeader headers[] = {{"Authorization", "Bearer token-1"}, {"User-Agent", "MyMod/2"}, {"X-Room", "7"}};
    request.headers = headers;
    request.header_count = 3;
    check(net.ws_connect_with(kMod, &request, on_event, &seen, &handle) == LUMA_PENDING, "ws_connect_with starts");
    check(wait_frames([&] { return !server.asked("/ws").empty(); }), "the server is asked");
    const std::string asked = server.asked("/ws");
    check(asked.find("\r\nAuthorization: Bearer token-1\r\n") != std::string::npos &&
              asked.find("\r\nX-Room: 7\r\n") != std::string::npos,
          "with the mod's headers");
    check(asked.find("\r\nUser-Agent: MyMod/2\r\n") != std::string::npos &&
              asked.find("User-Agent: Nebula") == std::string::npos,
          "the mod's User-Agent in place of the game's");
    (void)net.close(kMod, handle);
    for (const LumaNetHeader bad : {LumaNetHeader{"Host", "x"}, LumaNetHeader{"Upgrade", "x"},
                                    LumaNetHeader{"Sec-WebSocket-Key", "x"}, LumaNetHeader{"Connection", "x"},
                                    LumaNetHeader{"X-A", "a\r\nX-B: b"}, LumaNetHeader{"X A", "a"}}) {
        request.headers = &bad;
        request.header_count = 1;
        check(net.ws_connect_with(kMod, &request, on_event, &seen, &handle) == LUMA_E_ARGUMENT,
              std::string("refused header ") + bad.name);
    }
    request.header_count = 33;
    check(net.ws_connect_with(kMod, &request, on_event, &seen, &handle) == LUMA_E_ARGUMENT, "33 headers are too many");
    request.header_count = 0;
    request.headers = nullptr;
    request.size = 8;
    check(net.ws_connect_with(kMod, &request, on_event, &seen, &handle) == LUMA_E_ARGUMENT, "a short request is refused");
    (void)wait_frames([] { return false; }, 100);
}

}  // namespace

int main() {
#if defined(_WIN32)
    WSADATA data{};
    check(WSAStartup(MAKEWORD(2, 2), &data) == 0, "Winsock starts");
#endif
    addresses();
    lines();
    budgets();
    const auto providers = galaxy::luma_net::providers([](const char* line) {
        g_lines.emplace_back(line);
        std::printf("  (log %s)\n", line);
    });
    const LumaNetLocalService* net = nullptr;
    for (const LumaServiceProvider* provider : providers) {
        provider->registered(provider->user, &kernel());
        if (std::string_view(provider->name) == LUMA_NET_LOCAL_NAME) net = reinterpret_cast<const LumaNetLocalService*>(provider->table);
        if (std::string_view(provider->name) == LUMA_NET_INTERNET_NAME) g_inet = reinterpret_cast<const LumaNetInternetService*>(provider->table);
    }
    check(net != nullptr, "net.local is provided");
    g_net = net;
    if (net != nullptr) {
        providers.front()->mod_begin(providers.front()->user, kMod);
        redirects(*net);
        sockets_most(*net);
        discovery(*net);
        ws_headers(*net);
        internet_udp();
        request_host();
#if defined(_WIN32)
        pipe_rights(*net);
#endif
        providers.front()->mod_gone(providers.front()->user, kMod);
        frame();
        providers.front()->mod_end(providers.front()->user, kMod);
        check(trusts_its_root(*providers.front(), false), "the certificate the player was asked about is trusted");
        check(!trusts_its_root(*providers.front(), true), "a certificate put in its place since is not");
        by_name(*providers.front());
    }
    std::printf("%s: %d net service checks, %d failed\n", g_failures == 0 ? "PASS" : "FAILED", g_checks, g_failures);
    std::fflush(stdout);
    std::_Exit(g_failures == 0 ? 0 : 1);  // the service's I/O thread lives as long as the game does
}
