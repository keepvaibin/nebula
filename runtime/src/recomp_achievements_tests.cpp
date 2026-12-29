// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// recomp_achievements.h against a fake launcher on a pipe (a socket elsewhere) of a random name: nothing without a
// session, the table of numbers, hello and the definitions, unlocks before and during the session, mod achievements,
// Ranked and Casual over a reconnect, rubbish from the launcher, a launcher that does not read, and the quit.
#include "galaxy/recomp_achievements.h"

#include "galaxy/achievements.h"
#include "galaxy/test_temp.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {
namespace recomp = galaxy::recomp;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

int s_failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++s_failures;
    }
}

// The launcher's end of the channel.
class Launcher {
public:
    Launcher() {
        const std::string random = std::to_string(std::random_device{}()) + std::to_string(std::random_device{}() % 1000u);
#if defined(_WIN32)
        name_ = "\\\\.\\pipe\\nebula-rl-test-" + random;
        make();
#else
        name_ = "/tmp/nebula-rl-test-" + random;
        listener_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un un{};
        un.sun_family = AF_UNIX;
        name_.copy(un.sun_path, sizeof un.sun_path - 1u);
        expect(::bind(listener_, reinterpret_cast<const sockaddr*>(&un), sizeof un) == 0 && ::listen(listener_, 1) == 0,
               "the fake launcher listens");
#endif
    }
    ~Launcher() {
        drop();
#if !defined(_WIN32)
        ::close(listener_);
        ::unlink(name_.c_str());
#endif
    }
    Launcher(const Launcher&) = delete;
    Launcher& operator=(const Launcher&) = delete;

    [[nodiscard]] const std::string& name() const { return name_; }

    bool accept(std::chrono::milliseconds limit = 8000ms) {
        buffer_.clear();
#if defined(_WIN32)
        OVERLAPPED overlapped{};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool connected = ConnectNamedPipe(pipe_, &overlapped) != 0 || GetLastError() == ERROR_PIPE_CONNECTED;
        if (!connected && GetLastError() == ERROR_IO_PENDING) {
            connected = WaitForSingleObject(overlapped.hEvent, static_cast<DWORD>(limit.count())) == WAIT_OBJECT_0;
            if (!connected) CancelIo(pipe_);
            DWORD unused = 0;
            connected = GetOverlappedResult(pipe_, &overlapped, &unused, TRUE) != 0 && connected;
        }
        CloseHandle(overlapped.hEvent);
        return connected;
#else
        pollfd one{listener_, POLLIN, 0};
        if (::poll(&one, 1, static_cast<int>(limit.count())) <= 0) return false;
        fd_ = ::accept(listener_, nullptr, nullptr);
        return fd_ >= 0;
#endif
    }

    // The next line without its newline; empty when none came in time.
    std::string line(std::chrono::milliseconds limit = 5000ms) {
        const auto end = Clock::now() + limit;
        for (;;) {
            const std::size_t at = buffer_.find('\n');
            if (at != std::string::npos) {
                std::string out = buffer_.substr(0, at);
                buffer_.erase(0, at + 1u);
                return out;
            }
            char bytes[65536];
#if defined(_WIN32)
            DWORD waiting = 0;
            if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &waiting, nullptr)) return {};
            if (waiting != 0) {
                DWORD read = 0;
                OVERLAPPED overlapped{};
                if (!ReadFile(pipe_, bytes, std::min<DWORD>(waiting, sizeof bytes), nullptr, &overlapped) &&
                    GetLastError() != ERROR_IO_PENDING) {
                    return {};
                }
                if (!GetOverlappedResult(pipe_, &overlapped, &read, TRUE)) return {};
                buffer_.append(bytes, read);
                continue;
            }
#else
            pollfd one{fd_, POLLIN, 0};
            if (::poll(&one, 1, 5) > 0) {
                const auto got = ::recv(fd_, bytes, sizeof bytes, 0);
                if (got <= 0) return {};
                buffer_.append(bytes, static_cast<std::size_t>(got));
                continue;
            }
#endif
            if (Clock::now() >= end) return {};
            std::this_thread::sleep_for(2ms);
        }
    }

    void say(const std::string& bytes) {
#if defined(_WIN32)
        OVERLAPPED overlapped{};
        DWORD written = 0;
        if (!WriteFile(pipe_, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped) &&
            GetLastError() != ERROR_IO_PENDING) {
            expect(false, "the fake launcher writes");
            return;
        }
        const auto end = Clock::now() + 5s;
        while (!GetOverlappedResult(pipe_, &overlapped, &written, FALSE) && GetLastError() == ERROR_IO_INCOMPLETE) {
            if (Clock::now() >= end) CancelIo(pipe_);
            std::this_thread::sleep_for(2ms);
        }
        expect(written == bytes.size(), "the game reads what the launcher writes");
#else
        std::size_t done = 0;
        while (done < bytes.size()) {
            const auto sent = ::send(fd_, bytes.data() + done, bytes.size() - done, 0);
            if (sent <= 0) break;
            done += static_cast<std::size_t>(sent);
        }
        expect(done == bytes.size(), "the game reads what the launcher writes");
#endif
    }

    void drop() {
#if defined(_WIN32)
        if (pipe_ != INVALID_HANDLE_VALUE) {
            DisconnectNamedPipe(pipe_);
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
        }
#else
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
    }
    // Ends the connection; the next one is taken by accept().
    void restart() {
        drop();
#if defined(_WIN32)
        make();
#endif
    }

private:
#if defined(_WIN32)
    void make() {
        pipe_ = CreateNamedPipeA(name_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT, 1,
                                 512, 512, 0, nullptr);
        expect(pipe_ != INVALID_HANDLE_VALUE, "the fake launcher's pipe");
    }
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
#else
    int listener_ = -1;
    int fd_ = -1;
#endif
    std::string name_;
    std::string buffer_;
};

bool starts(const std::string& line, const std::string& with) { return line.rfind(with, 0) == 0; }
bool has(const std::string& line, const std::string& part) { return line.find(part) != std::string::npos; }
std::string native(std::uint32_t number) { return "{\"t\":\"native\",\"id\":" + std::to_string(number) + "}"; }
std::string earlier(std::uint32_t number) {
    return "{\"t\":\"native\",\"id\":" + std::to_string(number) + ",\"earlier\":true}";
}

// The numbers the launcher has stored against players: a line here never changes and never goes. A new achievement
// takes a new number at the end, here and in recomp_achievements.cpp.
const std::pair<std::uint32_t, const char*> kPinned[] = {
    {1, "first_star"},      {2, "gateway"},          {3, "robot_reactor"},  {4, "star_reactor"},  {5, "airship_armada"},
    {6, "dark_matter"},     {7, "lava_reactor"},     {8, "luigi_found"},    {9, "halfway"},       {10, "ending"},
    {11, "storybook"},      {12, "stars120"},        {13, "luigi120"},      {14, "grandfinale"},  {15, "comets"},
    {16, "daredevil"},      {17, "cosmic"},          {18, "speedy"},        {19, "purplecoins"},  {20, "hidden"},
    {21, "wayfarer"},       {22, "greenstars"},      {23, "trials"},        {24, "lumas"},        {25, "bank"},
    {26, "lives"},          {27, "no_miss_ending"},  {28, "no_miss_120"},   {29, "first_comet"},  {30, "red_star"},
    {31, "first_luma"},     {32, "luigi_play"},      {33, "bits1000"},      {34, "lives50"},      {35, "coins999"},
};

void table() {
    std::map<std::string, std::uint32_t> numbers;
    std::set<std::uint32_t> used;
    for (const recomp::Builtin& one : recomp::builtins()) {
        expect(used.insert(one.number).second, std::string("a number twice: ") + one.id);
        expect(one.number < recomp::kFirstModNumber && one.number != 0u, std::string("a number out of range: ") + one.id);
        numbers[one.id] = one.number;
    }
    expect(numbers.size() == std::size(kPinned) && recomp::builtins().size() == std::size(kPinned), "every number is pinned");
    for (const auto& [number, id] : kPinned) {
        expect(numbers.count(id) != 0u && numbers[id] == number, std::string("the pinned number of ") + id);
    }
    // Every achievement the game has, with its own English name and, where NebulaText has no tags, its hint.
    std::map<std::string, std::string> hints;
    const std::filesystem::path tsv =
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "localization" / "NebulaText.tsv";
    std::ifstream in(tsv, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        const std::string prefix = "AchievementHint.";
        const std::size_t tab = line.find('\t');
        if (!starts(line, prefix) || tab == std::string::npos) continue;
        hints[line.substr(prefix.size(), tab - prefix.size())] = line.substr(tab + 1u, line.find('\t', tab + 1u) - tab - 1u);
    }
    expect(!hints.empty(), "NebulaText.tsv is read");
    expect(galaxy::achievements::list().size() == recomp::builtins().size(), "one number for each achievement");
    for (const galaxy::achievements::Info& info : galaxy::achievements::list()) {
        const recomp::Builtin* found = nullptr;
        for (const recomp::Builtin& one : recomp::builtins()) {
            if (std::string_view(one.id) == info.id) found = &one;
        }
        expect(found != nullptr, std::string("no number: ") + std::string(info.id));
        if (found == nullptr) continue;
        expect(std::string_view(found->title) == info.name, std::string("title of ") + found->id);
        const std::string& hint = hints[found->id];
        if (hint.find('{') == std::string::npos) expect(hint == found->description, std::string("hint of ") + found->id);
        expect(std::string_view(found->description).find('{') == std::string_view::npos, std::string("a tag: ") + found->id);
    }
}

void nothing_without_a_session() {
    for (const char* session : {"", "nebula", "C:\\Windows\\win.ini", "\\\\elsewhere\\pipe\\x", "\\\\.\\pipe\\a\\b", "tcp:",
                                "tcp:0:k", "tcp:70000:k", "tcp:12:"}) {
        recomp::Options options;
        options.session = session;
        expect(!recomp::start(options), std::string("no session from '") + session + "'");
        expect(!recomp::running(), "nothing runs");
    }
    recomp::unlocked("first_star");
    recomp::casual("x");
    recomp::save_loaded(1);
    recomp::shutdown(100ms);
}

recomp::Options options_for(const Launcher& launcher, const std::filesystem::path& numbers) {
    recomp::Options options;
    options.session = launcher.name();
    options.version = "9.9.9";
    options.mod_numbers = numbers;
    return options;
}

void ranked_then_casual(const std::filesystem::path& folder) {
    Launcher launcher;
    recomp::Options options = options_for(launcher, folder / "numbers.tsv");
    options.earlier = {"first_star", "coins999", "no_such"};
    expect(recomp::start(options), "a session starts");
    expect(launcher.accept(), "the game connects");
    const std::string hello = launcher.line();
    expect(starts(hello, "{\"t\":\"hello\",\"sdk\":1,\"console\":\"native\",\"memory\":false,\"game\":\"nebula\"") &&
               has(hello, "\"version\":\"9.9.9\""),
           "hello first: " + hello);
    const std::string list = launcher.line();
    expect(starts(list, "{\"t\":\"native_list\"") && has(list, "\"id\":1,\"title\":\"A Star Is Born\"") &&
               has(list, "\"id\":35,"),
           "the definitions next, no casual in a clean session: " + list.substr(0, 200));
    expect(launcher.line() == earlier(1), "an earlier unlock");
    expect(launcher.line() == earlier(35), "the other earlier unlock");
    recomp::save_loaded(77);
    expect(launcher.line() == "{\"t\":\"save_loaded\",\"frame\":77}", "a save loaded");
    recomp::unlocked("gateway");
    expect(launcher.line() == native(2), "an unlock");

    // A mod's achievement: defined with the mod's name, and Casual before it.
    const recomp::ModAchievement mod{"mod:kit/jump", "High \"Jump\"\xff", "Jump.\n", "My Kit", false};
    const recomp::ModAchievement secret{"mod:kit/secret", "The Secret", "Behind the wall.", "My Kit", true};
    const recomp::ModAchievement both[] = {mod, secret};
    recomp::define_mods(both);
    const std::string with_mods = launcher.line();
    const std::uint32_t jump = recomp::mod_number_of("mod:kit/jump");
    expect(has(with_mods, "\"id\":" + std::to_string(jump) + ",\"title\":\"High \\\"Jump\\\"\xEF\xBF\xBD\"") &&
               has(with_mods, "\"description\":\"My Kit: Jump.\\u000a\""),
           "a mod's definition, escaped");
    expect(has(with_mods, "\"title\":\"Hidden achievement\"") && !has(with_mods, "Behind the wall"), "a hidden one kept");
    recomp::unlocked("mod:kit/jump");
    expect(starts(launcher.line(), "{\"t\":\"casual\""), "Casual before a mod's unlock");
    expect(launcher.line() == native(jump), "the mod's unlock");
    recomp::unlocked("mod:kit/secret");
    expect(has(launcher.line(), "Behind the wall"), "the hidden one's words with its unlock");
    expect(launcher.line() == native(recomp::mod_number_of("mod:kit/secret")), "the hidden one's unlock");
    recomp::casual("another reason");  // once is enough
    recomp::unlocked("halfway");
    expect(launcher.line() == native(9), "no second casual line");

    // A new connection says Casual again, right after hello.
    launcher.restart();
    expect(launcher.accept(), "the game connects again");
    expect(starts(launcher.line(), "{\"t\":\"hello\""), "hello again");
    const std::string again = launcher.line();
    expect(starts(again, "{\"t\":\"casual\""), "Casual again after a reconnect: " + again.substr(0, 80));
    expect(starts(launcher.line(), "{\"t\":\"native_list\""), "the definitions again");
    recomp::unlocked("ending");
    std::string got = launcher.line();
    while (starts(got, "{\"t\":\"casual\"")) got = launcher.line();
    expect(got == native(10), "an unlock after the reconnect: " + got);

    // Rubbish, a line with no end, and lines it has no use for.
    launcher.say("}{ nonsense\n\x01\x02\xff\n{\"t\":\"quiet\"}\n{\"t\":\"peek\",\"address\":0,\"size\":999999999}\n");
    launcher.say(std::string(1u << 20, '['));
    recomp::unlocked("storybook");
    expect(launcher.line() == native(11), "an unlock after rubbish");

    // The quit sends what waits.
    recomp::unlocked("lumas");
    recomp::shutdown(500ms);
    expect(launcher.line() == native(24), "the last unlock at the quit");
    expect(!recomp::running(), "stopped");
}

void casual_from_the_start_and_kept_numbers(const std::filesystem::path& folder) {
    // Two keys whose first number is the same: the second one found moves on, and both keep theirs.
    std::map<std::uint32_t, std::string> seen;
    std::string first, second;
    for (int i = 0; i < 2000000 && first.empty(); ++i) {
        const std::string key = "mod:collide/" + std::to_string(i);
        const auto [it, added] = seen.emplace(recomp::mod_number_of(key), key);
        if (!added) first = it->second, second = key;
    }
    expect(!first.empty(), "two keys with one number");
    const std::uint32_t number = recomp::mod_number_of(first);
    const std::filesystem::path numbers = folder / "kept.tsv";
    for (const bool swapped : {false, true}) {
        Launcher launcher;
        recomp::Options options = options_for(launcher, numbers);
        options.casual = "Mods are on";
        options.mods = {{first, "One", "", "C", false}, {second, "Two", "", "C", false}};
        if (swapped) std::swap(options.mods[0], options.mods[1]);
        options.earlier = {second};
        expect(recomp::start(options), "a Casual session starts");
        expect(launcher.accept(), "the game connects");
        expect(starts(launcher.line(), "{\"t\":\"hello\""), "hello");
        expect(launcher.line() == "{\"t\":\"casual\",\"reason\":\"Mods are on\"}", "Casual before anything else");
        expect(starts(launcher.line(), "{\"t\":\"native_list\""), "definitions");
        expect(launcher.line() == earlier(number + 1u), "the collided key keeps its own number");
        recomp::shutdown(200ms);
    }
}

void a_launcher_that_is_dead_or_slow(const std::filesystem::path&) {
    const auto quick = [](const char* what, auto&& work) {
        const auto before = Clock::now();
        work();
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - before);
        expect(took < 1000ms, std::string(what) + " took " + std::to_string(took.count()) + " ms");
    };
    {
        recomp::Options options;
#if defined(_WIN32)
        options.session = "\\\\.\\pipe\\nebula-rl-test-nobody";
#else
        options.session = "/tmp/nebula-rl-test-nobody";
#endif
        quick("a launcher that is not there", [&] {
            expect(recomp::start(options), "a session with nobody there");
            for (int i = 0; i < 10000; ++i) recomp::unlocked("lives");
            recomp::shutdown(300ms);
        });
    }
    Launcher launcher;
    expect(recomp::start(options_for(launcher, {})), "a session with a launcher that does not read");
    expect(launcher.accept(), "the game connects");
    std::this_thread::sleep_for(200ms);  // the worker is inside a write the launcher never takes
    quick("unlocks while the launcher reads nothing", [] {
        for (int i = 0; i < 1000; ++i) recomp::unlocked("lives");
        recomp::save_loaded(1);
    });
    quick("the quit while the launcher reads nothing", [] { recomp::shutdown(300ms); });
}

}  // namespace

int main() {
    const std::filesystem::path temp = galaxy::test_temp_path("galaxy-recomp-achievements");
    std::filesystem::remove_all(temp);
    std::filesystem::create_directories(temp);
    table();
    nothing_without_a_session();
    ranked_then_casual(temp);
    casual_from_the_start_and_kept_numbers(temp);
    a_launcher_that_is_dead_or_slow(temp);
    std::error_code error;
    std::filesystem::remove_all(temp, error);
    if (s_failures == 0) std::puts("recomp achievements: PASS");
    return s_failures == 0 ? 0 : 1;
}
