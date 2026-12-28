// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/screenshot.h"

#include "galaxy/atomic_file.h"
#include "galaxy/content_viewport.h"
#include "galaxy/path_text.h"
#include "galaxy/render/texture_pack.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace galaxy::render::screenshot {
namespace {

using Clock = std::chrono::steady_clock;

// The game's pictures presented without the notice before one is copied: more than are under way between the game's
// thread and the display.
constexpr unsigned kCleanPictures = 4u;
// A picture is taken as it is after this long: a display that shows in-between pictures only, or one picture over.
constexpr auto kLongestWait = std::chrono::milliseconds(500);

struct Job {
    std::tm when{};
    Clock::time_point asked{};  // the press
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<std::uint8_t> rgba;
    Captured done;      // a mod's (empty: a press)
    bool save = true;
};

struct Asked {
    std::tm when{};
    Clock::time_point at{};
    Captured done;
    bool save = true;
};

struct State {
    std::mutex lock;
    std::condition_variable idle;
    std::filesystem::path folder;
    std::deque<Asked> asked;  // not yet taken
    std::deque<Asked> taken;  // copied by the GPU, not yet delivered
    std::deque<Job> jobs;     // delivered, not yet written
    unsigned writing = 0u;    // jobs the thread holds now
    bool writing_save = false;  // and that one is a file
    bool thread = false;
    unsigned threads = 0u;    // writing threads started
    Notice notice;
    Card card;  // where it was drawn last
    // The render thread's: what it last saw of the notice and of the pictures.
    std::uint64_t seen_drawn = 0u;
    std::uint64_t last_picture = 0u;
    unsigned clean = kCleanPictures;
};

State& state() {
    static State* const s = new State;  // the writing thread may outlive static destructors
    return *s;
}

// False until the key is first pressed: till then nothing here locks, allocates or starts a thread.
std::atomic<bool> g_used{false};
std::atomic<unsigned> g_waiting{0u};      // asked, not yet taken
std::atomic<std::uint64_t> g_drawn{0u};   // game frames that drew the confirmation
std::atomic<bool> g_notice{false};        // a notice is set
std::atomic<bool> g_in_between{false};
std::atomic<bool> g_card{false};          // a card that opens the folder is on the screen

std::tm local_time(std::time_t now) {
    std::tm out{};
#if defined(_WIN32)
    localtime_s(&out, &now);
#else
    localtime_r(&now, &out);
#endif
    return out;
}

void say(State& s, bool saved, const std::filesystem::path& file) {
    const std::uint32_t next = s.notice.id + 1u;
    std::error_code error;
    s.notice = Notice{next != 0u ? next : 1u, saved, saved || std::filesystem::is_directory(s.folder, error), false,
                      galaxy::path_text(file.filename())};
    g_notice.store(true, std::memory_order_release);
}

// A picture that ends in a notice of its own is on its way.
bool saving(const State& s) {
    const auto file = [](const auto& each) { return each.save; };
    return s.writing_save || std::any_of(s.asked.begin(), s.asked.end(), file) || std::any_of(s.taken.begin(), s.taken.end(), file) ||
           std::any_of(s.jobs.begin(), s.jobs.end(), file);
}

// One thread at the program's own priority: below it, the picture was on disk as late as 19 s after the press on a busy
// computer, and a player who quit meanwhile had none. Encoding takes one processor for a fraction of a second.
void write_jobs() {
    State& s = state();
    for (;;) {
        Job job;
        std::filesystem::path folder;
        {
            const std::lock_guard<std::mutex> hold(s.lock);
            if (s.jobs.empty()) {
                s.thread = false;
                s.idle.notify_all();
                return;
            }
            job = std::move(s.jobs.front());
            s.jobs.pop_front();
            s.writing = 1u;
            s.writing_save = job.save;
            folder = s.folder;
        }
        if (job.done) {
            for (std::size_t i = 3u; i < job.rgba.size(); i += 4u) job.rgba[i] = 0xffu;
            try {
                job.done(job.width, job.height, job.save ? job.rgba : std::move(job.rgba));
            } catch (const std::exception& error) {
                std::cerr << "[screenshot] " << error.what() << '\n';
            }
            if (!job.save) {
                const std::lock_guard<std::mutex> hold(s.lock);
                s.writing = 0u;
                continue;
            }
        }
        std::filesystem::path file;
        try {
            file = save(folder, job.when, job.width, job.height, job.rgba);
        } catch (const std::exception& error) {
            std::cerr << "[screenshot] " << error.what() << '\n';
        }
        const std::lock_guard<std::mutex> hold(s.lock);
        s.writing = 0u;
        s.writing_save = false;
        say(s, !file.empty(), file);
        if (file.empty()) {
            std::cerr << "[screenshot] not saved\n";
        } else {
            std::cerr << "[screenshot] saved " << s.notice.file << ' ' << job.width << 'x' << job.height << ", "
                      << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - job.asked).count()
                      << " ms after the press\n";
        }
    }
}

}  // namespace

Size picture_size(Size rendered, Size view) noexcept {
    if (view.width == 0u || view.height == 0u) return rendered;
    const double grow = std::max({1.0, static_cast<double>(rendered.width) / view.width,
                                  static_cast<double>(rendered.height) / view.height});
    Size size{static_cast<std::uint32_t>(std::lround(view.width * grow)),
              static_cast<std::uint32_t>(std::lround(view.height * grow))};
    // A side that rounds to within two pixels of what was rendered is what was rendered: no resampling by a pixel.
    const auto snap = [](std::uint32_t& side, std::uint32_t wanted) {
        if (side + 2u >= wanted && side <= wanted + 2u) side = wanted;
    };
    if (grow > 1.0) {
        snap(size.width, rendered.width);
        snap(size.height, rendered.height);
    }
    return size;
}

std::filesystem::path free_name(const std::filesystem::path& folder, const std::tm& when) {
    char stem[64];
    std::snprintf(stem, sizeof(stem), "nebula-%04d%02d%02d-%02d%02d%02d", when.tm_year + 1900, when.tm_mon + 1, when.tm_mday,
                  when.tm_hour, when.tm_min, when.tm_sec);
    std::filesystem::path file = folder / (std::string(stem) + ".png");
    std::error_code error;
    for (unsigned next = 2u; std::filesystem::exists(file, error); ++next) {
        file = folder / (std::string(stem) + '-' + std::to_string(next) + ".png");
    }
    return file;
}

std::filesystem::path save(const std::filesystem::path& folder, const std::tm& when, std::uint32_t width,
                           std::uint32_t height, std::vector<std::uint8_t>& rgba) {
    if (folder.empty() || width == 0u || height == 0u ||
        rgba.size() < static_cast<std::size_t>(width) * height * 4u) {
        return {};
    }
    for (std::size_t i = 3u; i < rgba.size(); i += 4u) rgba[i] = 0xffu;
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) return {};
    const std::filesystem::path file = free_name(folder, when);
    std::filesystem::path partial = file;
    partial += ".part";
    if (write_png(partial, width, height, rgba.data())) {
        io::move_path(partial, file, error);
        if (!error) return file;
    }
    std::filesystem::remove(partial, error);
    return {};
}

void set_folder(std::filesystem::path folder) {
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    s.folder = std::move(folder);
}

bool request() { return request(Captured{}, true); }

bool request(Captured done, bool save) {
    g_used.store(true, std::memory_order_release);
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    if (s.asked.size() + s.taken.size() + s.jobs.size() + s.writing >= kMost) {
        std::cerr << "[screenshot] refused: " << kMost << " pictures still being saved\n";
        return false;
    }
    s.asked.push_back({local_time(std::time(nullptr)), Clock::now(), std::move(done), save});
    g_waiting.store(static_cast<unsigned>(s.asked.size()), std::memory_order_release);
    return true;
}

bool pending() noexcept { return g_waiting.load(std::memory_order_acquire) != 0u; }

void set_in_between(bool in_between) noexcept { g_in_between.store(in_between, std::memory_order_relaxed); }

bool copying() noexcept {
    if (!g_used.load(std::memory_order_acquire)) return false;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    return !s.taken.empty();
}

Size compose_size(Size window, Size internal) noexcept {
    return internal.width > window.width || internal.height > window.height ? internal : Size{};
}

bool frame_begins() noexcept {
    if (!pending()) return false;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    if (s.asked.empty()) return false;
    // (clean + 1: the picture this frame makes is counted when it is presented.)
    return Clock::now() - s.asked.front().at >= kLongestWait || s.clean + 1u >= kCleanPictures;
}

bool take(std::uint64_t picture, bool composed) {
    const std::uint64_t drawn = g_drawn.load(std::memory_order_relaxed);
    if (drawn == 0u && !pending()) return false;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    // The notice's trail: how many of the game's pictures have gone by since a frame last drew it.
    if (drawn != s.seen_drawn) {
        s.seen_drawn = drawn;
        s.clean = 0u;
        s.last_picture = picture;
    } else if (picture != s.last_picture) {
        s.last_picture = picture;
        if (s.clean < kCleanPictures) ++s.clean;
    }
    if (s.asked.empty()) return false;
    const bool long_waited = Clock::now() - s.asked.front().at >= kLongestWait;
    if (!composed) return false;
    if (!long_waited && (g_in_between.load(std::memory_order_relaxed) || s.clean < kCleanPictures)) return false;
    s.taken.push_back(s.asked.front());
    s.asked.pop_front();
    g_waiting.store(static_cast<unsigned>(s.asked.size()), std::memory_order_release);
    return true;
}

void deliver(std::uint32_t width, std::uint32_t height, const std::uint8_t* rows, std::size_t pitch, bool bgra) {
    const Clock::time_point from = Clock::now();
    Job job;
    job.width = width;
    job.height = height;
    const std::size_t row = static_cast<std::size_t>(width) * 4u;
    try {
        // Appended row by row: a 4K picture is 33 MB, and zeroing it first would double the render thread's work.
        job.rgba.reserve(row * height);
    } catch (const std::bad_alloc&) {
        abandon();
        return;
    }
    for (std::uint32_t y = 0u; y < height; ++y) {
        job.rgba.insert(job.rgba.end(), rows + y * pitch, rows + y * pitch + row);
    }
    if (bgra) {
        for (std::size_t i = 0u; i < job.rgba.size(); i += 4u) std::swap(job.rgba[i], job.rgba[i + 2u]);
    }
    // The only work of a screenshot the render thread waits for.
    std::cerr << "[screenshot] copied " << width << 'x' << height << " in "
              << std::chrono::duration<double, std::milli>(Clock::now() - from).count() << " ms\n";
    State& s = state();
    std::unique_lock<std::mutex> hold(s.lock);
    if (s.taken.empty()) return;
    job.when = s.taken.front().when;
    job.asked = s.taken.front().at;
    job.done = std::move(s.taken.front().done);
    job.save = s.taken.front().save;
    s.taken.pop_front();
    s.jobs.push_back(std::move(job));
    if (s.thread) return;
    s.thread = true;
    ++s.threads;
    try {
        std::thread(write_jobs).detach();
    } catch (const std::system_error&) {
        s.thread = false;
        std::deque<Job> lost;
        lost.swap(s.jobs);
        say(s, false, {});
        hold.unlock();
        for (Job& each : lost) {
            if (each.done) each.done(0u, 0u, {});
        }
    }
}

void abandon() {
    State& s = state();
    Asked lost;
    {
        const std::lock_guard<std::mutex> hold(s.lock);
        if (!s.taken.empty()) {
            lost = std::move(s.taken.front());
            s.taken.pop_front();
        }
        if (lost.save) say(s, false, {});
        std::cerr << "[screenshot] no picture could be copied\n";
    }
    if (lost.done) lost.done(0u, 0u, {});
}

void abandon_all() {
    if (!g_used.load(std::memory_order_acquire)) return;
    State& s = state();
    std::deque<Asked> lost;
    {
        const std::lock_guard<std::mutex> hold(s.lock);
        if (s.taken.empty()) return;
        lost.swap(s.taken);
        say(s, false, {});
        std::cerr << "[screenshot] the pictures under way went with the graphics device\n";
    }
    for (Asked& each : lost) {
        if (each.done) each.done(0u, 0u, {});
    }
}

bool wait(std::chrono::milliseconds limit) {
    if (!g_used.load(std::memory_order_acquire)) return true;
    State& s = state();
    std::unique_lock<std::mutex> hold(s.lock);
    if (s.idle.wait_for(hold, limit, [&s] { return !s.thread; })) return true;
    std::cerr << "[screenshot] still being written after " << limit.count() << " ms: not waited for\n";
    return false;
}

std::optional<Notice> notice() {
    if (!g_notice.load(std::memory_order_acquire)) return std::nullopt;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    if (saving(s)) return std::nullopt;
    return s.notice;
}

bool card_drawn(const Card& card) {
    const auto held = [] {
        if (pending()) card_gone();
        return pending();
    };
    if (held()) return false;
    // Counted, then asked again: a press that arrives in between finds this picture counted and waits for a clean one.
    g_drawn.fetch_add(1u);
    if (held()) return false;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    s.card = card;
    g_card.store(card.opens, std::memory_order_release);
    return true;
}

void card_gone() { g_card.store(false, std::memory_order_release); }

bool on_card(int x, int y) {
    if (!g_card.load(std::memory_order_acquire)) return false;
    const auto content = galaxy::g_presentation_content.read();
    if (!content || content->viewport.width <= 0 || content->viewport.height <= 0) return false;
    const float across = (static_cast<float>(x - content->viewport.left) + 0.5f) / static_cast<float>(content->viewport.width);
    const float down = (static_cast<float>(y - content->viewport.top) + 0.5f) / static_cast<float>(content->viewport.height);
    if (across < 0.0f || across > 1.0f || down < 0.0f || down > 1.0f) return false;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    return across >= s.card.left && across <= s.card.right && down >= s.card.top && down <= s.card.bottom;
}

CardClick click_card(bool down, int x, int y) {
    static bool held = false;  // the press was the card's: its release is too
    if (!down) return std::exchange(held, false) ? CardClick::Taken : CardClick::Passed;
    held = on_card(x, y);
    if (!held) return CardClick::Passed;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    return std::exchange(s.notice.opened, true) ? CardClick::Taken : CardClick::Open;
}

unsigned threads_started() {
    if (!g_used.load(std::memory_order_acquire)) return 0u;
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    return s.threads;
}

void reset_for_test() {
    wait();
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    s.asked.clear();
    s.taken.clear();
    s.notice = {};
    s.seen_drawn = s.last_picture = 0u;
    g_in_between.store(false);
    s.clean = kCleanPictures;
    g_card.store(false);
    g_waiting.store(0u);
    g_drawn.store(0u);
    g_notice.store(false);
}

}  // namespace galaxy::render::screenshot
