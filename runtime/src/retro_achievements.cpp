// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of RetroAchievements: the player's choice and token on file, the two threads (files; requests) and
// the one lock the session is used under.
#include "galaxy/retro_achievements.h"

#include "galaxy/atomic_file.h"
#include "retro_achievements_core.h"
#include "retro_achievements_crypto.h"
#include "retro_achievements_net.h"
#include "retro_achievements_phone.h"
#include "retro_achievements_qr.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include <wincrypt.h>
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

namespace galaxy::retro {
namespace {

using Clock = std::chrono::steady_clock;

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
}

// The token on file: Windows keeps it under the user's own key (DPAPI); elsewhere it lies in a folder only the user
// can enter.
std::string protect(const std::string& token) {
#if defined(_WIN32)
    DATA_BLOB in{static_cast<DWORD>(token.size()), reinterpret_cast<BYTE*>(const_cast<char*>(token.data()))};
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"Nebula RetroAchievements", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::string text = "dpapi:";
    for (DWORD i = 0; i < out.cbData; ++i) {
        constexpr char kHex[] = "0123456789abcdef";
        text += kHex[out.pbData[i] >> 4];
        text += kHex[out.pbData[i] & 15];
    }
    LocalFree(out.pbData);
    return text;
#else
    return "plain:" + token;
#endif
}

std::string unprotect(const std::string& stored) {
#if defined(_WIN32)
    if (stored.rfind("dpapi:", 0) != 0) return {};
    std::string bytes;
    const auto hex = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (std::size_t i = 6; i + 1 < stored.size(); i += 2) bytes += static_cast<char>(hex(stored[i]) * 16 + hex(stored[i + 1]));
    DATA_BLOB in{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())};
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    const std::string token(reinterpret_cast<const char*>(out.pbData), out.cbData);
    LocalFree(out.pbData);
    return token;
#else
    return stored.rfind("plain:", 0) == 0 ? stored.substr(6) : std::string();
#endif
}

// RetroAchievements' hash of the disc: what the import wrote beside game.pak, else the known dumps of the two releases
// whose images at hand carry the console maker's signature (docs/engine/retro-memory.md). The US release has none here.
std::string disc_hash(const Config& config) {
    std::string text;
    std::filesystem::path beside = config.pak;
    beside += ".rahash";
    if (!config.pak.empty() && io::read_file(beside, text) == io::ReadResult::Found) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
        if (text.size() == 32u && text.find_first_not_of("0123456789abcdef") == std::string::npos) return text;
    }
    if (config.disc_id.rfind("RMGP01", 0) == 0) return "0128a1e25b16d967b8dd3e404076efbc";
    if (config.disc_id.rfind("RMGJ01", 0) == 0) return "5c5ef042c38df9ae4f3cc43e8bc52c33";
    return {};
}

struct Job {
    std::uint64_t order = 0u;
    std::filesystem::path path;  // a file's job
    std::string contents;
    bool remove = false;
    HttpRequest request;  // a request's job
    std::uint64_t session = 0u;
};

struct Hub final : Env {
    std::mutex mutex;  // over everything below, the session included
    std::condition_variable wake;
    Config config;
    std::string user;
    std::string stored_token;  // as on file
    std::string hash;
    std::unique_ptr<Session> session;
    std::uint64_t session_number = 0u;
    std::unique_ptr<PhoneServer> phone;
    bool phone_got = false;
    std::deque<Job> writes;
    std::deque<Job> requests;
    std::uint64_t order = 0u;
    std::uint64_t written = 0u;  // the order of the last file job done
    bool writing = false;
    bool threads = false;
    std::uint64_t last_frame = 0u;

    std::atomic<bool> running{false};  // a session is there: the game gives its state

    // Env: called by the session, so with `mutex` held.
    void send(HttpRequest request) override {
        Job job;
        job.order = ++order;
        job.request = std::move(request);
        job.session = session_number;
        requests.push_back(std::move(job));
        wake.notify_all();
    }
    void write_file(const std::filesystem::path& path, std::string contents, bool remove) override {
        Job job;
        job.order = ++order;
        job.path = path;
        job.contents = std::move(contents);
        job.remove = remove;
        writes.push_back(std::move(job));
        wake.notify_all();
    }
    std::int64_t unix_time() override { return static_cast<std::int64_t>(std::time(nullptr)); }
    std::uint64_t milliseconds() override { return now_ms(); }
    void log(const std::string& line) override {
        if (config.log) config.log("RetroAchievements: " + line);
    }

    std::filesystem::path folder() const { return config.folder / "retroachievements"; }

    void write_loop() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            wake.wait(lock, [this] { return !writes.empty(); });
            Job job = std::move(writes.front());
            writes.pop_front();
            writing = true;
            lock.unlock();
            std::error_code error;
            if (job.remove) {
                std::filesystem::remove(job.path, error);
            } else {
                std::filesystem::create_directories(job.path.parent_path(), error);
#if !defined(_WIN32)
                std::filesystem::permissions(job.path.parent_path(), std::filesystem::perms::owner_all, error);
#endif
                if (!io::write_file_atomically(job.path, job.contents)) {
                    const std::lock_guard<std::mutex> relock(mutex);
                    log("a file could not be written");
                }
            }
            lock.lock();
            written = job.order;
            writing = false;
            wake.notify_all();
        }
    }

    void request_loop() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            wake.wait_for(lock, std::chrono::milliseconds(phone != nullptr ? 200 : 1000), [this] { return !requests.empty(); });
            poll_phone();
            // Without the game's state for a second (the title, a load, the menu): pings and retries go on.
            if (session != nullptr && now_ms() - last_frame > 1000u) session->idle();
            take_credentials();
            if (requests.empty()) continue;
            Job job = std::move(requests.front());
            requests.pop_front();
            // What was to be written before this request is on the disk before it leaves.
            wake.wait(lock, [this, &job] { return !writing && (writes.empty() || writes.front().order > job.order); });
            if (job.session != session_number || session == nullptr) {
                wipe(job.request.body);
                continue;
            }
            const std::string agent = config.user_agent;
            lock.unlock();
            std::string answer;
            const int status = https_post(job.request.url, job.request.body, job.request.content_type, agent, answer);
            wipe(job.request.body);
            lock.lock();
            if (job.session == session_number && session != nullptr) {
                session->complete(job.request.id, status, answer);
                take_credentials();
            }
            wipe(answer);
        }
    }

    void start_threads() {
        if (threads) return;
        threads = true;
        // For the process's life, as the hub itself: a request on its way is never waited for at the end.
        std::thread([this] { write_loop(); }).detach();
        std::thread([this] { request_loop(); }).detach();
    }

    void store() {
        std::string text = std::string("on=") + (enabled ? "1" : "0") + "\n";
        if (!user.empty() && !stored_token.empty()) text += "user=" + user + "\ntoken=" + stored_token + "\n";
        start_threads();
        write_file(folder() / "account.txt", std::move(text), false);
    }

    void load() {
        std::string text;
        if (config.folder.empty() || io::read_file(folder() / "account.txt", text) != io::ReadResult::Found) return;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            if (line == "on=1") enabled = true;
            if (line.rfind("user=", 0) == 0) user = line.substr(5);
            if (line.rfind("token=", 0) == 0) stored_token = line.substr(6);
        }
    }

    void start_session() {
        if (session != nullptr || config.folder.empty() || config.test_run) return;
        start_threads();
        hash = disc_hash(config);
        ++session_number;
        session = std::make_unique<Session>(*this, folder(), hash, config.disc_id);
        running.store(true, std::memory_order_release);
        if (!user.empty() && !stored_token.empty()) {
            std::string token = unprotect(stored_token);
            if (!token.empty()) session->login_token(user, token);
            wipe(token);
        }
    }

    void end_session() {
        running.store(false, std::memory_order_release);
        ++session_number;
        for (Job& job : requests) wipe(job.request.body);
        requests.clear();
        session.reset();
    }

    void take_credentials() {
        if (session == nullptr) return;
        Credentials got;
        if (!session->take_credentials(got)) return;
        user = got.user;
        stored_token = protect(got.token);
        if (stored_token.empty()) log("the token could not be protected, so it is not kept");
        wipe(got.token);
        store();
    }

    void sign_in(const std::string& name, std::string& secret, bool is_token) {
        if (enabled) start_session();
        if (session != nullptr && !name.empty() && !secret.empty()) {
            // Another account: the session starts afresh.
            if (session->status().state != State::SignedOut) {
                end_session();
                user.clear();
                stored_token.clear();
                start_session();
            }
            if (is_token) {
                session->login_token(name, secret);
                user = name;
                stored_token = protect(secret);
                store();
            } else {
                session->login_password(name, secret);
            }
        }
        wipe(secret);
    }

    void poll_phone() {
        if (phone == nullptr) return;
        if (std::optional<PhoneSignInResult> got = phone->take()) {
            phone_got = true;
            sign_in(got->user, got->password, false);
        }
    }

    bool enabled = false;
};

Hub& hub() {
    static Hub* const made = new Hub;  // never destroyed: its threads outlive the game's end
    return *made;
}

}  // namespace

void configure(Config config) {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    h.config = std::move(config);
    h.load();
    if (h.enabled) h.start_session();
}

void set_enabled(bool on) {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    if (h.config.folder.empty() || h.enabled == on) return;
    h.enabled = on;
    if (on) {
        h.start_session();
    } else {
        h.phone.reset();
        h.end_session();
    }
    h.store();
}

View view() {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    View out;
    out.enabled = h.enabled;
    out.user = h.user;
    if (!h.enabled) return out;
    if (h.config.test_run) {
        out.connection = Connection::TestRun;
        return out;
    }
    if (h.session == nullptr) return out;
    const Status status = h.session->status();
    out.connection = static_cast<Connection>(static_cast<int>(Connection::SignedOut) + static_cast<int>(status.state));
    static_assert(static_cast<int>(Connection::ServerError) - static_cast<int>(Connection::SignedOut) ==
                  static_cast<int>(State::ServerError));
    out.offline = status.offline;
    if (!status.user.empty()) out.user = status.user;
    out.supported = status.supported;
    out.total = status.total;
    out.unsent = status.unsent;
    return out;
}

void sign_in_password(const std::string& user, std::string& password) {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    h.sign_in(user, password, false);
}

void sign_in_token(const std::string& user, std::string& token) {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    h.sign_in(user, token, true);
}

void sign_out(bool drop_unsent) {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    if (h.session != nullptr) {
        h.session->sign_out(drop_unsent);
        h.end_session();
    } else if (drop_unsent && !h.user.empty()) {
        h.start_threads();
        h.write_file(Session::queue_path(h.folder(), h.user), {}, true);
    }
    wipe(h.stored_token);
    h.user.clear();
    h.store();
    if (h.enabled) h.start_session();
}

std::string phone_start(const PhonePage& texts) {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    if (!h.enabled || h.config.folder.empty()) return {};
    PhoneTexts page{texts.language, texts.title, texts.intro, texts.user, texts.password,
                    texts.button,   texts.sent,  texts.failed, texts.expired, texts.warning};
    h.phone = std::make_unique<PhoneServer>();
    h.phone_got = false;
    if (!h.phone->start(page, h.config.test_run)) {
        h.phone.reset();
        return {};
    }
    h.start_threads();
    h.wake.notify_all();
    return h.phone->url();
}

bool phone_waiting() {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    if (h.phone == nullptr) return false;
    h.poll_phone();
    return !h.phone_got && h.phone->open();
}

bool phone_arrived() {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    return h.phone_got;
}

void phone_stop() {
    Hub& h = hub();
    const std::lock_guard<std::mutex> lock(h.mutex);
    h.poll_phone();
    h.phone.reset();
}

bool wanted() {
    return hub().running.load(std::memory_order_acquire);
}

void frame(const NebulaRetroState& state) {
    Hub& h = hub();
    if (!h.running.load(std::memory_order_acquire)) return;
    const std::lock_guard<std::mutex> lock(h.mutex);
    if (h.session == nullptr) return;
    h.last_frame = now_ms();
    h.session->frame(state);
}

bool take_unlock(std::string& title) {
    Hub& h = hub();
    if (!h.running.load(std::memory_order_acquire)) return false;
    const std::lock_guard<std::mutex> lock(h.mutex);
    Unlock unlock;
    if (h.session == nullptr || !h.session->take_unlock(unlock)) return false;
    title = std::move(unlock.title);
    return true;
}

void flush() {
    Hub& h = hub();
    std::unique_lock<std::mutex> lock(h.mutex);
    if (!h.threads) return;
    h.wake.wait_for(lock, std::chrono::seconds(2), [&h] { return h.writes.empty() && !h.writing; });
}

QrPicture qr_picture(const std::string& text, std::uint32_t scale) {
    const QrCode code = make_qr(text);
    QrPicture out;
    if (code.size == 0) return out;
    constexpr int kQuiet = 4;
    out.width = static_cast<std::uint32_t>(code.size + 2 * kQuiet) * scale;
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.width * 4u, static_cast<char>(0xff));
    for (std::uint32_t y = 0; y < out.width; ++y) {
        for (std::uint32_t x = 0; x < out.width; ++x) {
            const int mx = static_cast<int>(x / scale) - kQuiet;
            const int my = static_cast<int>(y / scale) - kQuiet;
            if (mx >= 0 && my >= 0 && mx < code.size && my < code.size && code.dark(mx, my)) {
                for (int c = 0; c < 3; ++c) out.rgba[(static_cast<std::size_t>(y) * out.width + x) * 4u + c] = 0;
            }
        }
    }
    return out;
}

}  // namespace galaxy::retro
