// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The net services (luma_net.cpp) through their own tables, with a kernel of this test's: a redirect to another server never
// carries the mod's keys and one to the same server does, a dropped body takes its description with it, and a mod's pipe is
// this account's alone. Then the two judgements apart from sockets (galaxy/luma_net_rules.h): the addresses, and header lines.
#include "galaxy/asset_store.h"
#include "galaxy/luma_net_rules.h"
#include "galaxy/luma_net_service.h"
#include "galaxy/mod_plugins.h"
#include "galaxy/mods.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"

#include <luma_net.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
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

}  // namespace

int main() {
#if defined(_WIN32)
    WSADATA data{};
    check(WSAStartup(MAKEWORD(2, 2), &data) == 0, "Winsock starts");
#endif
    addresses();
    lines();
    const auto providers = galaxy::luma_net::providers([](const char* line) {
        g_lines.emplace_back(line);
        std::printf("  (log %s)\n", line);
    });
    const LumaNetLocalService* net = nullptr;
    for (const LumaServiceProvider* provider : providers) {
        provider->registered(provider->user, &kernel());
        if (std::string_view(provider->name) == LUMA_NET_LOCAL_NAME) net = reinterpret_cast<const LumaNetLocalService*>(provider->table);
    }
    check(net != nullptr, "net.local is provided");
    g_net = net;
    if (net != nullptr) {
        providers.front()->mod_begin(providers.front()->user, kMod);
        redirects(*net);
#if defined(_WIN32)
        pipe_rights(*net);
#endif
        providers.front()->mod_gone(providers.front()->user, kMod);
        frame();
        providers.front()->mod_end(providers.front()->user, kMod);
        check(trusts_its_root(*providers.front(), false), "the certificate the player was asked about is trusted");
        check(!trusts_its_root(*providers.front(), true), "a certificate put in its place since is not");
    }
    std::printf("%s: %d net service checks, %d failed\n", g_failures == 0 ? "PASS" : "FAILED", g_checks, g_failures);
    std::fflush(stdout);
    std::_Exit(g_failures == 0 ? 0 : 1);  // the service's I/O thread lives as long as the game does
}
