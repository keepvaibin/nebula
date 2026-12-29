// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// recomp_achievements.h: the queue, the worker and the connection.
#include "galaxy/recomp_achievements.h"

#include "galaxy/atomic_file.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace galaxy::recomp {
namespace {

using Clock = std::chrono::steady_clock;

constexpr Builtin kBuiltins[] = {
    {1u, "first_star", "A Star Is Born",
     "Grab your very first Power Star.", 20u},
    {2u, "gateway", "Welcome Aboard",
     "Finish talking to Rosalina in the Comet Observatory after the first Grand Star.", 20u},
    {3u, "robot_reactor", "Mega Takedown",
     "Topple Megaleg in Bowser Jr.'s Robot Reactor and bring the Fountain back to life.", 20u},
    {4u, "star_reactor", "Reactor Overload",
     "Defeat Bowser in Bowser's Star Reactor and fire up the Kitchen.", 20u},
    {5u, "airship_armada", "Sink the Fleet",
     "Sink Bowser Jr.'s Airship Armada and open the Bedroom.", 20u},
    {6u, "dark_matter", "Anti-Matter? I Barely Know Her!",
     "Defeat Bowser in Bowser's Dark Matter Plant and restart the Engine Room.", 20u},
    {7u, "lava_reactor", "Too Hot to Handle",
     "Cool down Bowser Jr.'s Lava Reactor and open the Garden.", 20u},
    {8u, "luigi_found", "Found You, Luigi!",
     "Rescue Luigi from the haunted mansion in Ghostly Galaxy.", 20u},
    {9u, "halfway", "Halfway There",
     "Collect 60 Power Stars.", 20u},
    {10u, "ending", "The Universe Reborn",
     "Defeat Bowser in Bowser's Galaxy Reactor and save the universe.", 20u},
    {11u, "storybook", "The Mother of Stars",
     "Read every chapter of Rosalina's storybook.", 20u},
    {12u, "stars120", "Super Mario Galaxy",
     "Collect all 120 Power Stars.", 50u},
    {13u, "luigi120", "Super Luigi Galaxy",
     "Collect all 120 Power Stars as Luigi.", 50u},
    {14u, "grandfinale", "Grand Finale",
     "Celebrate in the Grand Finale Galaxy and get its Power Star.", 50u},
    {15u, "comets", "Comet Chaser",
     "Clear every Speedy, Daredevil, Cosmic and Fast Foes Comet.", 50u},
    {16u, "daredevil", "One-Hit Wonder",
     "Clear every Daredevil Comet, where a single hit costs a life.", 50u},
    {17u, "cosmic", "Light-Years Ahead",
     "Win every Cosmic Comet race against your cosmic double.", 50u},
    {18u, "speedy", "Beat the Clock",
     "Clear every Speedy Comet before time runs out.", 50u},
    {19u, "purplecoins", "Purple Reign",
     "Get the Power Star from every purple coin challenge.", 50u},
    {20u, "hidden", "Hidden Treasures",
     "Find every hidden Power Star.", 50u},
    {21u, "wayfarer", "Galactic Wayfarer",
     "Get at least one Power Star in every galaxy.", 50u},
    {22u, "greenstars", "Going Green",
     "Find all three Green Stars.", 50u},
    {23u, "trials", "Trial Run",
     "Conquer the three hardest trial galaxies.", 50u},
    {24u, "lumas", "All You Can Eat",
     "Feed every Hungry Luma until it transforms into a new galaxy.", 50u},
    {25u, "bank", "Star Bit Tycoon",
     "Stash away 9,999 Star Bits.", 50u},
    {26u, "lives", "1UP Hoarder",
     "Stock up the maximum of 99 lives.", 50u},
    {27u, "no_miss_ending", "One-Life Wonder",
     "Defeat Bowser in Bowser's Galaxy Reactor without ever losing a life.", 50u},
    {28u, "no_miss_120", "Cosmic Immortal",
     "Collect all 120 Power Stars without losing a life, then beat Bowser in Bowser's Galaxy Reactor once more.", 50u},
    {29u, "first_comet", "Wish Upon A Star",
     "Clear your first Prankster Comet challenge.", 10u},
    {30u, "red_star", "All Aboard Air Mario!",
     "Find the Red Star and take to the skies as Flying Mario.", 10u},
    {31u, "first_luma", "Snack Time",
     "Feed a Hungry Luma until it transforms into a new galaxy.", 10u},
    {32u, "luigi_play", "Green Means Go",
     "Get a Power Star as Luigi.", 10u},
    {33u, "bits1000", "Pocketful of Star Bits",
     "Stash away 1,000 Star Bits.", 10u},
    {34u, "lives50", "Life of the Party",
     "Have 50 lives in reserve at once.", 10u},
    {35u, "coins999", "Coin-noisseur",
     "Collect 999 coins over your adventures.", 10u},
};

constexpr std::uint32_t kLastModNumber = 0x7FFFFFFFu;
constexpr std::uint32_t kModGamerscore = 10u;
constexpr std::size_t kQueueMost = 4096u;
constexpr std::size_t kModsMost = 2048u;
constexpr std::size_t kKeyMost = 300u;
constexpr std::size_t kTitleMost = 128u;
constexpr std::size_t kDescriptionMost = 512u;
constexpr std::uintmax_t kNumbersFileMost = 1u << 20;
constexpr auto kRetry = std::chrono::seconds(2);
constexpr auto kWriteLimit = std::chrono::seconds(5);
constexpr auto kIdle = std::chrono::milliseconds(50);
constexpr std::string_view kProtocolConsole = "native";
constexpr int kProtocolSdk = 1;

// ---- JSON lines.

// The length of the well-formed UTF-8 sequence at `text[at]`, or 0.
std::size_t utf8_length(std::string_view text, std::size_t at) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char first = byte(at);
    if (first < 0x80u) return 1u;
    std::size_t length = 0u;
    unsigned code = 0u, least = 0u;
    if ((first & 0xE0u) == 0xC0u) length = 2u, code = first & 0x1Fu, least = 0x80u;
    else if ((first & 0xF0u) == 0xE0u) length = 3u, code = first & 0x0Fu, least = 0x800u;
    else if ((first & 0xF8u) == 0xF0u) length = 4u, code = first & 0x07u, least = 0x10000u;
    else return 0u;
    if (at + length > text.size()) return 0u;
    for (std::size_t i = 1u; i < length; ++i) {
        if ((byte(at + i) & 0xC0u) != 0x80u) return 0u;
        code = (code << 6u) | (byte(at + i) & 0x3Fu);
    }
    const bool fits = code >= least && code <= 0x10FFFFu && !(code >= 0xD800u && code <= 0xDFFFu);
    return fits ? length : 0u;
}

// `text` as a JSON string of at most `most` bytes of characters; a byte that is no UTF-8 becomes U+FFFD (a mod's words
// are whatever its file holds).
void put_string(std::string& out, std::string_view text, std::size_t most) {
    out += '"';
    std::size_t used = 0u;
    for (std::size_t at = 0u; at < text.size();) {
        const std::size_t length = utf8_length(text, at);
        const std::size_t costs = length == 0u ? 3u : length;
        if (used + costs > most) break;
        used += costs;
        if (length == 0u) {
            out += "\xEF\xBF\xBD";
            ++at;
            continue;
        }
        const unsigned char c = static_cast<unsigned char>(text[at]);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20u) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", c);
            out += escaped;
        } else {
            out.append(text.substr(at, length));
        }
        at += length;
    }
    out += '"';
}

std::string casual_line(std::string_view reason) {
    std::string line = "{\"t\":\"casual\",\"reason\":";
    put_string(line, reason, kTitleMost);
    return line + "}\n";
}

std::string native_line(std::uint32_t number, bool earlier) {
    return "{\"t\":\"native\",\"id\":" + std::to_string(number) + (earlier ? ",\"earlier\":true}\n" : "}\n");
}

// ---- The session's name.

struct Address {
    std::string path;  // a pipe name or a socket path
    std::string key;   // tcp only
    unsigned port = 0u;
};

bool printable(std::string_view text) noexcept {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x20u && c != 0x7F; });
}

bool parse_address(std::string_view session, Address& out) {
    if (session.empty() || session.size() > 1024u || !printable(session)) return false;
#if defined(_WIN32)
    // A pipe on this computer and nothing else: a session naming a file or another computer's pipe is refused.
    constexpr std::string_view kPipe = "\\\\.\\pipe\\";
    if (session.size() <= kPipe.size() || session.size() > 256u) return false;
    for (std::size_t i = 0u; i < kPipe.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(session[i])) != kPipe[i]) return false;
    }
    if (session.substr(kPipe.size()).find_first_of("\\/") != std::string_view::npos) return false;
    out.path = session;
    return true;
#else
    if (session.starts_with("tcp:")) {
        const std::size_t colon = session.find(':', 4u);
        if (colon == std::string_view::npos || colon == 4u || colon > 9u) return false;
        unsigned port = 0u;
        for (const char c : session.substr(4u, colon - 4u)) {
            if (c < '0' || c > '9') return false;
            port = port * 10u + static_cast<unsigned>(c - '0');
        }
        const std::string_view key = session.substr(colon + 1u);
        if (port == 0u || port > 65535u || key.empty() || key.size() > 256u) return false;
        out.port = port;
        out.key = key;
        return true;
    }
    if (session.front() != '/' || session.size() >= sizeof(sockaddr_un{}.sun_path)) return false;
    out.path = session;
    return true;
#endif
}

// ---- The connection: no call waits past its deadline.

// The time a write has: its own, or the quit's when that is sooner.
struct Deadline {
    Clock::time_point own;
    const std::atomic<Clock::rep>* quit;  // Clock ticks; 0 while the game runs
    [[nodiscard]] bool passed() const noexcept {
        const auto now = Clock::now();
        const Clock::rep end = quit->load();
        return now >= own || (end != 0 && now.time_since_epoch().count() >= end);
    }
};

#if defined(_WIN32)
class Channel {
public:
    ~Channel() { close(); }
    [[nodiscard]] bool is_open() const noexcept { return pipe_ != INVALID_HANDLE_VALUE; }
    bool open(const Address& address) {
        const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, address.path.c_str(), -1, nullptr, 0);
        if (size <= 0) return false;
        std::wstring name(static_cast<std::size_t>(size), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, address.path.c_str(), -1, name.data(), size);
        // Anonymous: the other end never acts as this program's user through this handle.
        const DWORD flags = FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS;
        pipe_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, flags, nullptr);
        if (pipe_ == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(name.c_str(), 100)) {
            pipe_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, flags, nullptr);
        }
        if (pipe_ == INVALID_HANDLE_VALUE) return false;
        if (event_ == nullptr) event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (event_ == nullptr) close();
        return is_open();
    }
    void close() noexcept {
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    bool write(std::string_view bytes, const Deadline& deadline) noexcept {
        OVERLAPPED overlapped{};
        overlapped.hEvent = event_;
        ResetEvent(event_);
        DWORD written = 0;
        if (!WriteFile(pipe_, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            while (WaitForSingleObject(event_, 20) == WAIT_TIMEOUT) {
                if (!deadline.passed()) continue;
                CancelIoEx(pipe_, &overlapped);
                break;
            }
        }
        return GetOverlappedResult(pipe_, &overlapped, &written, TRUE) && written == bytes.size();
    }
    // The bytes read and dropped, or -1 when the connection is gone.
    int drain() noexcept {
        DWORD waiting = 0;
        if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &waiting, nullptr)) return -1;
        if (waiting == 0) return 0;
        char bytes[4096];
        OVERLAPPED overlapped{};
        overlapped.hEvent = event_;
        ResetEvent(event_);
        DWORD read = 0;
        if (!ReadFile(pipe_, bytes, std::min<DWORD>(waiting, sizeof bytes), nullptr, &overlapped) &&
            GetLastError() != ERROR_IO_PENDING) {
            return -1;
        }
        return GetOverlappedResult(pipe_, &overlapped, &read, TRUE) ? static_cast<int>(read) : -1;
    }

    Channel() = default;
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;

public:
    void release_event() noexcept {
        if (event_ != nullptr) CloseHandle(event_);
        event_ = nullptr;
    }
};
#else
class Channel {
public:
    ~Channel() { close(); }
    [[nodiscard]] bool is_open() const noexcept { return fd_ >= 0; }
    bool open(const Address& address) {
        const bool tcp = address.port != 0u;
        fd_ = ::socket(tcp ? AF_INET : AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) return false;
        (void)::fcntl(fd_, F_SETFD, FD_CLOEXEC);
        (void)::fcntl(fd_, F_SETFL, ::fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
#if defined(SO_NOSIGPIPE)
        const int on = 1;
        (void)::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        int result = -1;
        if (tcp) {
            sockaddr_in in{};
            in.sin_family = AF_INET;
            in.sin_port = htons(static_cast<std::uint16_t>(address.port));
            in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            result = ::connect(fd_, reinterpret_cast<const sockaddr*>(&in), sizeof in);
        } else {
            sockaddr_un un{};
            un.sun_family = AF_UNIX;
            address.path.copy(un.sun_path, sizeof un.sun_path - 1u);
            result = ::connect(fd_, reinterpret_cast<const sockaddr*>(&un), sizeof un);
        }
        if (result != 0 && errno == EINPROGRESS && ready(POLLOUT, 200)) {
            int error = 0;
            socklen_t length = sizeof error;
            result = ::getsockopt(fd_, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0 ? 0 : -1;
        }
        if (result != 0) close();
        return is_open();
    }
    void close() noexcept {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    bool write(std::string_view bytes, const Deadline& deadline) noexcept {
#if defined(MSG_NOSIGNAL)
        constexpr int kFlags = MSG_NOSIGNAL;
#else
        constexpr int kFlags = 0;
#endif
        while (!bytes.empty()) {
            const auto sent = ::send(fd_, bytes.data(), bytes.size(), kFlags);
            if (sent > 0) {
                bytes.remove_prefix(static_cast<std::size_t>(sent));
                continue;
            }
            if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
            if (deadline.passed()) return false;
            (void)ready(POLLOUT, 20);
        }
        return true;
    }
    int drain() noexcept {
        char bytes[4096];
        const auto got = ::recv(fd_, bytes, sizeof bytes, 0);
        if (got > 0) return static_cast<int>(got);
        return got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    }
    void release_event() noexcept {}

    Channel() = default;
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

private:
    bool ready(short events, int milliseconds) const noexcept {
        pollfd one{fd_, events, 0};
        return ::poll(&one, 1, milliseconds) > 0;
    }
    int fd_ = -1;
};
#endif

// ---- The session.

struct Mod {
    std::uint32_t number = 0u;
    ModAchievement words;
};

struct Session {
    Address address;
    std::string version;
    std::filesystem::path numbers_file;

    std::mutex mutex;  // what follows
    std::condition_variable wake;
    std::deque<std::string> queue;
    std::string casual;
    std::vector<Mod> mods;
    std::map<std::uint32_t, std::string> numbers;  // every mod number given, with its key
    bool numbers_changed = false;
    bool stop = false;

    std::atomic<Clock::rep> quit_by{0};
    std::thread thread;
};

std::mutex g_mutex;
std::shared_ptr<Session> g_session;

std::shared_ptr<Session> session() noexcept {
    const std::lock_guard<std::mutex> lock(g_mutex);
    return g_session;
}

void push(Session& s, std::string line) {
    if (s.queue.size() < kQueueMost) s.queue.push_back(std::move(line));
}

bool set_casual(Session& s, std::string_view reason) {
    if (!s.casual.empty()) return false;
    s.casual = reason.empty() ? std::string_view("The game was changed") : reason;
    s.queue.push_back(casual_line(s.casual));  // never dropped: it must go before any later unlock
    return true;
}

void put_definition(std::string& out, std::uint32_t number, std::string_view title, std::string_view description,
                    std::uint32_t gamerscore) {
    if (out.back() != '[') out += ',';
    out += "{\"id\":" + std::to_string(number) + ",\"title\":";
    put_string(out, title, kTitleMost);
    out += ",\"description\":";
    put_string(out, description, kDescriptionMost);
    out += ",\"gamerscore\":" + std::to_string(gamerscore) + "}";
}

std::string definitions_line(const Session& s) {
    std::string line = "{\"t\":\"native_list\",\"achievements\":[";
    for (const Builtin& one : kBuiltins) {
        put_definition(line, one.number, one.title, one.description, one.gamerscore);
    }
    for (const Mod& mod : s.mods) {
        // A hidden one keeps its words until it is unlocked.
        const std::string description =
            mod.words.mod_name + ": " + (mod.words.hidden ? "Hidden achievement." : mod.words.description);
        put_definition(line, mod.number, mod.words.hidden ? std::string_view("Hidden achievement") : mod.words.name,
                       description, kModGamerscore);
    }
    return line + "]}\n";
}

bool mod_key(std::string_view key) noexcept {
    return key.starts_with("mod:") && key.size() > 4u && key.size() <= kKeyMost && printable(key);
}

std::uint32_t number_for(Session& s, const std::string& key) {
    for (const auto& [number, known] : s.numbers) {
        if (known == key) return number;
    }
    std::uint32_t number = mod_number_of(key);
    while (s.numbers.count(number) != 0u) number = number == kLastModNumber ? kFirstModNumber : number + 1u;
    s.numbers.emplace(number, key);
    s.numbers_changed = true;
    return number;
}

// True when a definition is new or says something else now.
bool take_mods(Session& s, std::span<const ModAchievement> mods) {
    bool changed = false;
    for (const ModAchievement& one : mods) {
        if (!mod_key(one.key)) continue;
        const auto known = std::find_if(s.mods.begin(), s.mods.end(), [&](const Mod& m) { return m.words.key == one.key; });
        if (known == s.mods.end()) {
            if (s.mods.size() >= kModsMost) continue;
            s.mods.push_back({number_for(s, one.key), one});
            changed = true;
        } else if (known->words.name != one.name || known->words.description != one.description ||
                   known->words.mod_name != one.mod_name) {
            const bool shown = !known->words.hidden;
            known->words = one;
            known->words.hidden = one.hidden && !shown;
            changed = true;
        }
    }
    return changed;
}

// "<number>\t<key>" lines. A line that is not one, or that gives a number or a key twice, is left out.
void load_numbers(Session& s) {
    std::error_code error;
    if (s.numbers_file.empty() || std::filesystem::file_size(s.numbers_file, error) > kNumbersFileMost || error) return;
    std::ifstream in(s.numbers_file, std::ios::binary);
    std::map<std::string, std::uint32_t> keys;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t tab = line.find('\t');
        if (tab == 0u || tab == std::string::npos || tab > 10u) continue;
        std::uint64_t number = 0u;
        bool digits = true;
        for (std::size_t i = 0u; i < tab; ++i) {
            digits = digits && line[i] >= '0' && line[i] <= '9';
            number = number * 10u + static_cast<std::uint64_t>(line[i] - '0');
        }
        const std::string key = line.substr(tab + 1u);
        if (!digits || number < kFirstModNumber || number > kLastModNumber || !mod_key(key) || keys.count(key) != 0u) continue;
        if (s.numbers.emplace(static_cast<std::uint32_t>(number), key).second) keys.emplace(key, 0u);
    }
}

std::string hello_line(const Session& s) {
    std::string line = "{\"t\":\"hello\",\"sdk\":" + std::to_string(kProtocolSdk) + ",\"console\":";
    put_string(line, kProtocolConsole, kTitleMost);
    line += ",\"memory\":false,\"game\":\"nebula\",\"version\":";
    put_string(line, s.version, kTitleMost);
    return line + "}\n";
}

void run(const std::shared_ptr<Session>& s) {
    Channel channel;
    std::deque<std::string> opening;  // a new connection's first lines
    Clock::time_point retry = Clock::now();
    bool tried_at_quit = false;
    const auto send = [&](const std::string& line) {
        const Deadline deadline{Clock::now() + kWriteLimit, &s->quit_by};
        if (channel.write(line, deadline)) return true;
        channel.close();
        retry = Clock::now() + kRetry;
        return false;
    };
    for (;;) {
        std::unique_lock<std::mutex> lock(s->mutex);
        const bool stopping = s->stop;
        const bool waiting = !s->queue.empty();
        lock.unlock();
        // At the quit one more try for what waits.
        if (!channel.is_open() && (stopping ? waiting && !tried_at_quit : Clock::now() >= retry)) {
            tried_at_quit = stopping;
            retry = Clock::now() + kRetry;
            if (channel.open(s->address)) {
                opening.clear();
                if (!s->address.key.empty()) opening.push_back(s->address.key + "\n");
                lock.lock();
                opening.push_back(hello_line(*s));
                if (!s->casual.empty()) opening.push_back(casual_line(s->casual));
                opening.push_back(definitions_line(*s));
                lock.unlock();
            }
        }
        // What the launcher says is read, so that it never waits for this end, and dropped.
        for (int reads = 0; channel.is_open() && reads < 64; ++reads) {
            const int got = channel.drain();
            if (got < 0) channel.close();
            if (got <= 0) break;
        }
        while (channel.is_open() && !opening.empty() && send(opening.front())) opening.pop_front();
        while (channel.is_open() && opening.empty()) {
            lock.lock();
            if (s->queue.empty()) {
                lock.unlock();
                break;
            }
            const std::string line = s->queue.front();
            lock.unlock();
            if (!send(line)) break;  // it goes again, whole, on the next connection
            lock.lock();
            s->queue.pop_front();
            lock.unlock();
            const Clock::rep end = s->quit_by.load();
            if (end != 0 && Clock::now().time_since_epoch().count() >= end) break;
        }
        lock.lock();
        if (s->numbers_changed && !s->numbers_file.empty()) {
            std::string text;
            for (const auto& [number, key] : s->numbers) text += std::to_string(number) + "\t" + key + "\n";
            s->numbers_changed = false;
            lock.unlock();
            (void)io::write_file_atomically(s->numbers_file, text);
            lock.lock();
        }
        if (stopping) break;
        s->wake.wait_for(lock, kIdle);
    }
    channel.close();
    channel.release_event();
}

}  // namespace

std::span<const Builtin> builtins() noexcept { return kBuiltins; }

std::uint32_t mod_number_of(std::string_view key) noexcept {
    std::uint32_t hash = 2166136261u;  // FNV-1a
    for (const char c : key) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    return kFirstModNumber + hash % (kLastModNumber - kFirstModNumber + 1u);
}

bool start(Options options) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (g_session != nullptr) return false;
    try {
        auto s = std::make_shared<Session>();
        if (!parse_address(options.session, s->address)) return false;
        s->version = std::move(options.version);
        s->numbers_file = std::move(options.mod_numbers);
        load_numbers(*s);
        s->casual = std::move(options.casual);
        (void)take_mods(*s, options.mods);
        for (const std::string& key : options.earlier) {
            for (const Builtin& one : kBuiltins) {
                if (key == one.id) push(*s, native_line(one.number, true));
            }
            for (const Mod& mod : s->mods) {
                if (key == mod.words.key) push(*s, native_line(mod.number, true));
            }
        }
        s->thread = std::thread(run, s);
        g_session = std::move(s);
        return true;
    } catch (...) {
        return false;
    }
}

bool running() noexcept { return session() != nullptr; }

void casual(std::string_view reason) noexcept {
    const auto s = session();
    if (s == nullptr) return;
    try {
        const std::lock_guard<std::mutex> lock(s->mutex);
        if (set_casual(*s, reason)) s->wake.notify_all();
    } catch (...) {
    }
}

void define_mods(std::span<const ModAchievement> mods) noexcept {
    const auto s = session();
    if (s == nullptr) return;
    try {
        const std::lock_guard<std::mutex> lock(s->mutex);
        if (!take_mods(*s, mods)) return;
        push(*s, definitions_line(*s));
        s->wake.notify_all();
    } catch (...) {
    }
}

void unlocked(std::string_view key) noexcept {
    const auto s = session();
    if (s == nullptr) return;
    try {
        const std::lock_guard<std::mutex> lock(s->mutex);
        for (const Builtin& one : kBuiltins) {
            if (key == one.id) {
                push(*s, native_line(one.number, false));
                s->wake.notify_all();
                return;
            }
        }
        if (!mod_key(key)) return;
        set_casual(*s, "A mod's achievement");
        auto mod = std::find_if(s->mods.begin(), s->mods.end(), [&](const Mod& m) { return m.words.key == key; });
        const bool unknown = mod == s->mods.end();
        if (unknown) {
            const ModAchievement words{std::string(key), std::string(key.substr(4u)), "", "Mod", false};
            if (!take_mods(*s, {&words, 1u})) return;
            mod = s->mods.end() - 1;
        }
        if (unknown || mod->words.hidden) {
            mod->words.hidden = false;
            push(*s, definitions_line(*s));
        }
        push(*s, native_line(mod->number, false));
        s->wake.notify_all();
    } catch (...) {
    }
}

void unlocked_earlier(std::span<const std::string> keys) noexcept {
    const auto s = session();
    if (s == nullptr) return;
    try {
        const std::lock_guard<std::mutex> lock(s->mutex);
        for (const std::string& key : keys) {
            for (const Builtin& one : kBuiltins) {
                if (key == one.id) push(*s, native_line(one.number, true));
            }
            for (const Mod& mod : s->mods) {
                if (key == mod.words.key) push(*s, native_line(mod.number, true));
            }
        }
        s->wake.notify_all();
    } catch (...) {
    }
}

void save_loaded(std::uint64_t frame) noexcept {
    const auto s = session();
    if (s == nullptr) return;
    try {
        const std::lock_guard<std::mutex> lock(s->mutex);
        push(*s, "{\"t\":\"save_loaded\",\"frame\":" + std::to_string(frame) + "}\n");
        s->wake.notify_all();
    } catch (...) {
    }
}

void shutdown(std::chrono::milliseconds limit) noexcept {
    std::shared_ptr<Session> s;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        s = std::move(g_session);
        g_session = nullptr;
    }
    if (s == nullptr) return;
    s->quit_by.store((Clock::now() + limit).time_since_epoch().count());
    {
        const std::lock_guard<std::mutex> lock(s->mutex);
        s->stop = true;
        s->wake.notify_all();
    }
    // Every wait of the worker ends by quit_by.
    if (s->thread.joinable()) s->thread.join();
}

}  // namespace galaxy::recomp
