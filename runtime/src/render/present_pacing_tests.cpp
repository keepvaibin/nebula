// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Whole launches of the game on a simulated monitor, driven by the real classes: the vblank clock and the rate rule
// (display_rate.h), the variable-refresh proof (variable_refresh.h), the frame schedule and its display model
// (frame_schedule.h), the presents in flight (present_in_flight.h) and the rate functions (render_config.h), joined as
// the three Windows renderers join them. The monitor is a fixed one (a refresh every period) or a variable one (G-Sync,
// FreeSync: it refreshes when a picture comes, no sooner than its mode's period after the last), and the vblank clock
// hears of its refreshes as WaitForVBlank does, some late and some missed.
//
// The fault: a 165 Hz monitor whose start ran at about 75 pictures a second stayed at 74 to 80 on some starts, in
// menus, play and the benchmark. Each launch is run with 2.0.0's rules too (`old`), so a pass says the simulated
// monitor would have shown the fault.
#include "galaxy/render/display_rate.h"
#include "galaxy/render/frame_schedule.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/present_in_flight.h"
#include "galaxy/render/present_rate.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/variable_refresh.h"

#include "galaxy/game_step.h"

#include "vblank_clock_200.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace galaxy::render;
using galaxy::kGameStepRate;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what.c_str());
        ++failures;
    }
}

constexpr std::int64_t kFrequency = 10'000'000;  // Windows' performance counter
constexpr double kStep = static_cast<double>(kFrequency) / kGameStepRate;
constexpr std::int64_t ms(double t) { return static_cast<std::int64_t>(t * static_cast<double>(kFrequency) / 1000.0); }

struct MonitorKind {
    double mode_hz = 165.0;  // what Windows says
    double true_hz = 165.0;
    bool variable = false;
};

// The monitor and the swap chain's queue before it. A picture is shown at the first refresh after it is ready, one a
// refresh, in order; composed (`hold`), that many refreshes later.
struct SimMonitor {
    double period = 0.0;
    double longest = 0.0;  // a variable one shows its picture again after this long without a new one
    bool variable = false;
    int hold = 0;
    double last = 0.0;
    struct Queued {
        std::uint64_t id = 0;
        std::int64_t ready = 0;
        bool at_once = false;  // FIFO_RELAXED with nothing queued at the last refresh: shown as it comes, torn
    };
    std::deque<Queued> queue;
    struct Shown {
        std::uint64_t id = 0;  // the picture (0: the one before again)
        double at = 0.0;
        bool refresh = true;
    };

    void become(const MonitorKind& kind) {
        period = static_cast<double>(kFrequency) / kind.true_hz;
        longest = static_cast<double>(kFrequency) / kRangeLowestHz;
        variable = kind.variable;
    }
    [[nodiscard]] bool at_once() const {
        return !variable && hold == 0 && !queue.empty() && queue.front().at_once &&
               static_cast<double>(queue.front().ready) < last + period;
    }
    [[nodiscard]] double next() const {
        if (at_once()) return std::max(last, static_cast<double>(queue.front().ready));
        if (!variable) return last + period;
        const double repeat = last + longest;
        return queue.empty() ? repeat : std::min(repeat, std::max(last + period, static_cast<double>(queue.front().ready)));
    }
    Shown step() {
        const double at = next();
        if (at_once()) {
            const std::uint64_t id = queue.front().id;
            queue.pop_front();
            return {id, at, false};
        }
        last = at;
        if (queue.empty() || static_cast<double>(queue.front().ready) + (variable ? 0.0 : hold * period) > at + 0.5) return {0u, at, true};
        const std::uint64_t id = queue.front().id;
        queue.pop_front();
        return {id, at, true};
    }
    // When a queued picture will be shown.
    [[nodiscard]] std::int64_t shows(std::uint64_t id) const {
        SimMonitor ahead = *this;
        for (;;) {
            if (const Shown shown = ahead.step(); shown.id == id) return static_cast<std::int64_t>(std::llround(shown.at));
        }
    }
    [[nodiscard]] bool queued(std::uint64_t id) const {
        return std::any_of(queue.begin(), queue.end(), [id](const Queued& q) { return q.id == id; });
    }
};

enum class Api {
    Direct3D12,
    Direct3D11,
    Vulkan,         // present timing reports the presents shown and takes none's time: NVIDIA on Windows
    VulkanWaits,    // present wait alone
    VulkanRelaxed,  // present wait alone, a late present may go out as FIFO_RELAXED
};
const char* name(Api api) {
    constexpr const char* kNames[]{"Direct3D 12", "Direct3D 11", "Vulkan", "Vulkan, waits alone", "Vulkan, relaxed"};
    return kNames[static_cast<int>(api)];
}
enum class Screen { Play, Menu };

struct Launch {
    MonitorKind monitor;
    Api api = Api::Direct3D12;
    float limit = 0.0f;  // the FRAME RATE row: 0 the display's own
    bool vsync = true;
    Screen screen = Screen::Play;
    double start_hz = 75.0;  // the pictures a second of the start (logos, loads, shaders made)
    double start_s = 6.0;
    int hold = 0;            // refreshes the compositor keeps a picture on a fixed display
    double gpu_ms = 2.5;
    double draw_ms = 1.2;    // the render thread's time for a picture, on average
    bool first_missed = false;  // the clock's second wake comes a vblank late
    bool old_rate = false;      // 2.0.0's vblank clock and rate
    bool old_wait = false;      // 2.0.0's judgement of the presents in flight
    bool old_idle = false;      // 2.0.0's rule for a still picture's slots
    bool phone = false;         // a phone's: every second free slot (render_core.cpp)
    double play_s = 14.0;
    unsigned seed = 1u;
    double moved_at_s = 0.0;  // when the window moves to `second`, or its mode changes (0: never)
    MonitorKind second{};
    double remade_at_s = 0.0;  // when the swap chain is made again (a resize; 0: never)
    double longer_at_s = 0.0;  // when the compositor begins to hold a picture a refresh longer (0: never), and when it stops
    double longer_to_s = 1e9;
    unsigned images = PresentsInFlight::kMost + 1u;  // Vulkan's, on a surface whose least is two (vk::fifo_images)
};

struct Outcome {
    double shown_hz = 0.0;    // pictures shown a second over the last four seconds
    double rate_hz = 0.0;     // the rate the renderer took
    double delay_ms = 0.0;    // from the game's time in a picture to its showing, on average over them
    double uneven_ms = 0.0;   // the standard deviation of that
    double still_hz = 0.0;    // the still pictures shown again a second, from a menu's opening
    unsigned depth = 1u;
    bool variable = false;
    bool grid = false;
};

class Game final : public ScheduleDisplay {
public:
    explicit Game(const Launch& launch)
        : l_(launch), random_(launch.seed), kind_(launch.monitor), model_(kFrequency), schedule_(*this, kFrequency) {
        monitor_.become(kind_);
        monitor_.hold = l_.hold;
        monitor_.last = static_cast<double>(kFrequency) + chance(0.0, monitor_.period);
        now_ = kFrequency;
        clock_.restart(kind_.mode_hz);
    }

    Outcome run() {
        load();
        return play();
    }

    // The two switches the game says "I load" and "I play" with are the process's own, as the game is one a process: games
    // that run at the same time load together, then play together (test_every_monitor).
    static void say_loading(bool loading) {
        g_scene_loading.store(loading ? 1 : 0);
        g_screen_covered.store(0);
    }

    // The start: whole pictures as they come, with no slot. The game says that it loads, and that it plays from then on.
    void load(bool say = true) {
        const std::int64_t begin = begin_ = now_;
        play_ = begin + ms(l_.start_s * 1000.0);
        const std::int64_t end = end_ = play_ + ms(l_.play_s * 1000.0);
        counted_from_ = end - 4 * kFrequency;
        counted_to_ = end;
        moved_ = l_.moved_at_s > 0.0 ? begin + ms(l_.moved_at_s * 1000.0) : std::numeric_limits<std::int64_t>::max();
        if (say) say_loading(true);
        while (now_ < play_) {
            const std::int64_t due = now_ + ms(1000.0 / l_.start_hz * chance(0.9, 1.1));
            present(0, 0.0, ms(0.5));
            until(due);
        }
    }

    // Play: 60 steps a second, each list a few milliseconds after its step.
    Outcome play(bool say = true) {
        if (say) say_loading(false);
        const std::int64_t play = play_, end = end_;
        const std::int64_t menu = l_.screen == Screen::Menu ? play + 3 * kFrequency : end;
        std::int64_t step = 0;
        double clock = static_cast<double>(play);
        for (;; clock += kStep) {
            // A game held back by its presents drops the time it lost, as its step clock does.
            clock = std::max(clock, static_cast<double>(now_) - kStep);
            step = std::llround(clock);
            if (step >= menu) break;
            serve(step + kFrequency / 5000);
            until(step + kFrequency / 5000);
            schedule_.note_step(now_, 0u);
            const std::int64_t arrived = step + ms(chance(2.0, 5.0));
            serve(arrived);
            until(arrived);
            // A limit of 30: every second of the game's steps has a picture.
            if (l_.limit > 0.0f && l_.limit < 31.0f && (++thirty_ & 1u) != 0u) continue;
            list(arrived, step);
        }
        // A menu over the paused game: the game asks for its picture again 60 times a second, and the slots between
        // show it again (RenderCore::render_loop, overlay_idle_presents).
        std::int64_t due = 0;  // 2.0.0's
        StillSlots still;
        while (now_ < end) {
            const std::int64_t period = l_.old_idle ? schedule_.slot_period() : schedule_.still_period();
            const bool idles = !schedule_.busy() && (schedule_.unbounded() || (period > 0 && period * 61 < kFrequency));
            if (schedule_.busy()) {
                serve(std::min(end, now_ + ms(1.0)));
                until(now_ + ms(0.5));
                continue;
            }
            if (idles) {
                due = due == 0 ? now_ + period : due;
                still.enter(now_, period, last_present_);
            } else {
                due = 0;
                still.leave();
            }
            const std::int64_t slot = l_.old_idle ? due : still.due();
            if (step <= now_) {
                step = step + std::llround(kStep) > now_ ? step + std::llround(kStep) : now_;
                present(0, 0.0, ms(0.4));
            } else if (idles && slot <= now_) {
                const bool again = l_.old_idle ? last_present_ < due - period : still.take(now_, period, last_present_);
                if (again || schedule_.unbounded()) {
                    present(0, 0.0, ms(0.3));
                    ++still_presents_;
                    if (!l_.phone && StillSlots::every_slot(l_.vsync)) still.presented(last_present_);
                }
                if (l_.old_idle) {
                    due += period;
                    if (period > 0 && now_ >= due) due += ((now_ - due) / period + 1) * period;
                }
            } else {
                until(idles ? std::min(step, slot) : step);
            }
        }
        Outcome out;
        out.shown_hz = static_cast<double>(shown_count_) / 4.0;
        out.rate_hz = rate_hz_;
        out.still_hz = l_.screen == Screen::Menu ? static_cast<double>(still_presents_) * kFrequency / static_cast<double>(end - menu) : 0.0;
        out.depth = in_flight_.depth();
        out.variable = variable_;
        std::int64_t vblank = 0, period = 0;
        out.grid = grid(vblank, period);
        if (!delays_.empty()) {
            double sum = 0.0, squares = 0.0;
            for (const double d : delays_) sum += d;
            out.delay_ms = sum / static_cast<double>(delays_.size());
            for (const double d : delays_) squares += (d - out.delay_ms) * (d - out.delay_ms);
            out.uneven_ms = std::sqrt(squares / static_cast<double>(delays_.size()));
        }
        return out;
    }

    // ScheduleDisplay, as RenderCore::ScheduleView answers it.
    ScheduleSettings settings() const override { return {rate(), l_.vsync}; }
    bool vblank_grid(std::int64_t& vblank, std::int64_t& period) const override {
        return l_.vsync && grid(vblank, period);
    }
    bool variable_refresh(double& cap) const override {
        cap = probe_hz_ > 1.0 ? probe_hz_ : variable_ ? rate_hz_ : 0.0;
        return probe_hz_ > 1.0 || variable_;
    }
    double generated_gpu_ms() const override { return l_.gpu_ms; }
    bool temporal_upscaling() const override { return false; }
    void suspend_temporal_upscaling(double) override {}
    void reset_generated_gpu_ms() override {}
    bool benchmark() const override { return false; }
    bool display_time(std::int64_t present, std::int64_t& shown) const override {
        shown = 0;
        return l_.vsync && model_.display_time(present, shown);
    }
    bool last_shown(ShownPicture& picture) override { return model_.take_shown(picture); }
    unsigned present_queue() const override { return dxgi() || l_.api == Api::Vulkan ? 1u : 0u; }
    bool queue_time(std::int64_t present, std::int64_t& shown) const override {
        shown = 0;
        return l_.vsync && model_.queue_time(present, shown);
    }

private:
    [[nodiscard]] bool dxgi() const { return l_.api == Api::Direct3D12 || l_.api == Api::Direct3D11; }
    [[nodiscard]] double chance(double low, double high) {
        return low + (high - low) * std::uniform_real_distribution<double>(0.0, 1.0)(random_);
    }
    [[nodiscard]] double rate() const { return present_frame_rate(l_.limit, l_.vsync ? 1u : 0u, rate_hz_); }
    [[nodiscard]] bool interpolates() const { return interpolated_frames_per_game_frame(rate()) != 0u; }
    [[nodiscard]] bool grid(std::int64_t& vblank, std::int64_t& period) const {
        if (!l_.old_rate) return clock_.grid(vblank, period);
        vblank = old_clock_.vblank;
        period = old_clock_.period;
        return period != 0;
    }

    // The monitor goes on to `moment`, the vblank clock's thread waking at its refreshes.
    void watch(std::int64_t moment) {
        while (monitor_.next() <= static_cast<double>(moment)) {
            const SimMonitor::Shown shown = monitor_.step();
            const std::uint64_t id = shown.id;
            const auto at = static_cast<std::int64_t>(std::llround(shown.at));
            if (id != 0u) {
                shown_[id % shown_.size()] = {id, at};
                if (at >= counted_from_ && at < counted_to_) {
                    ++shown_count_;
                    if (const double content = content_[id % content_.size()]; content > 0.0) {
                        delays_.push_back((static_cast<double>(at) - content) * 1000.0 / static_cast<double>(kFrequency));
                    }
                }
            }
            if (!shown.refresh) continue;
            ++wakes_;
            if ((l_.first_missed && wakes_ == 2u) || chance(0.0, 1.0) < 0.002) continue;  // its wake missed the vblank
            const std::int64_t woken = at + ms(chance(0.0, 1.0) < 0.01 ? chance(0.1, 1.5) : chance(0.0, 0.06));
            if (l_.old_rate) {
                old_clock_.wake(woken);
            } else if (clock_.wake(woken) && kind_.mode_hz != clock_.mode_hz()) {
                clock_.restart(kind_.mode_hz);
                ask_ = true;
            }
        }
    }
    void until(std::int64_t moment) {
        now_ = std::max(now_, moment);
        if (now_ >= moved_) {
            moved_ = std::numeric_limits<std::int64_t>::max();
            kind_ = l_.second;
            monitor_.become(kind_);
            ask_ = true;
            if (l_.old_rate) old_clock_ = OldVblankClock{};
        }
        const double at_s = static_cast<double>(now_ - begin_) / static_cast<double>(kFrequency);
        monitor_.hold = l_.hold + (l_.longer_at_s > 0.0 && at_s >= l_.longer_at_s && at_s < l_.longer_to_s ? 1 : 0);
        if (l_.remade_at_s > 0.0 && first_id_ == 1u && now_ >= begin_ + ms(l_.remade_at_s * 1000.0)) {
            first_id_ = id_ + 1u;
            last_call_ = 0;
            relaxed_ = 0u;
            in_flight_.reset();
            model_.reset();
            monitor_.queue.clear();
        }
        watch(now_);
    }

    void refresh_rate() {
        std::int64_t vblank = 0, period = 0;
        const double timed = grid(vblank, period) ? timed_hz(period, kFrequency) : 0.0;
        const double hz = l_.old_rate ? (timed > 0.0 ? timed : kind_.mode_hz) : display_rate(kind_.mode_hz, timed).hz;
        if (ask_ || asked_hz_ != kind_.mode_hz) {
            asked_hz_ = kind_.mode_hz;
            ask_ = false;
            question_.ask(ticks(kind_.mode_hz), ticks(kRangeLowestHz));
        }
        variable_ = question_.varies(true);
        const double next = variable_ ? question_.cap_hz(kind_.mode_hz, kStartMarginSeconds) : hz;
        if (std::abs(next - rate_hz_) >= 0.1) rate_hz_ = next;
        rate_read_ = now_;
    }
    static std::int64_t ticks(double hz) { return static_cast<std::int64_t>(static_cast<double>(kFrequency) / hz + 0.5); }

    // A picture drawn and presented, as the renderers' present functions do. `content`: the game's time it shows.
    void present(std::int64_t moment, double content, std::int64_t work) {
        if (rate_hz_ == 0.0 || ask_ || now_ - rate_read_ >= kFrequency / 2 || question_.varies(true) != variable_) refresh_rate();
        until(now_ + work);
        // An image to draw into: the one of the picture before those the display still has, free when the next is shown.
        if (!dxgi() && l_.vsync && id_ + 2u >= first_id_ + l_.images) wait_shown(id_ + 2u - l_.images, kFrequency / 10);
        gpu_free_ = std::max(gpu_free_, now_) + ms(l_.gpu_ms * chance(0.9, 1.1));
        const std::int64_t drawn = gpu_free_;
        probe_hz_ = question_.probing(true, l_.vsync, probe_keeps_steps(rate_hz_, kGameStepRate)) ? question_.probe_hz(kFrequency) : 0.0;
        const float paced = paced_proof_rate(paced_present_rate(l_.limit, l_.vsync ? 1u : 0u, variable_, rate_hz_), probe_hz_);
        const bool hold = probe_hz_ > 0.0 || (variable_ && l_.vsync);
        const std::int64_t held = hold && paced > 1.0f && std::isfinite(paced) ? ticks(paced) : 0;
        if (!interpolates()) {
            if (held != 0 && last_paced_ != 0) until(last_paced_ + held + ms(chance(0.0, 0.03)));
            last_paced_ = held != 0 ? now_ : 0;
        }
        const std::int64_t ready = now_;
        const std::uint64_t id = ++id_;
        content_[id % content_.size()] = content;
        if (!l_.vsync) {
            // Shown at once, torn: the display is not waited for, only the GPU.
            until(gpu_free_ - ms(l_.gpu_ms));
            if (now_ >= counted_from_ && now_ < counted_to_) ++shown_count_;
            last_present_ = now_;
            return;
        }
        if (dxgi()) {
            // The frame latency object: the present before is taken for its refresh.
            if (monitor_.queued(id - 1u)) {
                const std::int64_t taken = monitor_.shows(id - 1u) -
                                           (monitor_.variable ? 0 : static_cast<std::int64_t>((monitor_.hold + 1) * monitor_.period));
                until(taken + ms(chance(0.0, 0.05)));
            }
        } else {
            wait_as_vulkan(moment, held);
        }
        const std::int64_t call = now_;
        const bool late = l_.api == Api::VulkanRelaxed && last_present_ != 0 && probe_hz_ <= 0.0 &&
                          static_cast<double>(call - last_present_) > 1.25 * static_cast<double>(kFrequency) / rate();
        monitor_.queue.push_back({id, std::max(call, drawn), late && monitor_.queue.empty()});
        model_.presented(id, moment, ready, call);
        question_.presented(id, call, held);
        if (late) relaxed_ = id;
        last_call_ = call;
        last_present_ = now_;
        if (!dxgi() && l_.api != Api::Vulkan && probe_hz_ > 0.0 && rate_hz_ > 1.0) {
            const unsigned back = in_flight_.depth();
            if (id + 1u >= first_id_ + back) {
                const std::int64_t from = now_;
                const std::uint64_t before = id + 1u - back;
                wait_shown(before, static_cast<std::int64_t>(4.0 * static_cast<double>(kFrequency) / rate_hz_));
                if (now_ - from >= kFrequency / 10'000 && moment_of(before) != 0) question_.shown(before, now_);
                if (moment_of(before) != 0) judge(back, from, held);
            }
        } else {
            report();
        }
    }
    [[nodiscard]] std::int64_t moment_of(std::uint64_t id) const {
        const auto& s = shown_[id % shown_.size()];
        return s.first == id ? s.second : 0;
    }
    void wait_shown(std::uint64_t id, std::int64_t most) {
        if (monitor_.queued(id)) until(std::min(now_ + most, monitor_.shows(id) + ms(chance(0.0, 0.1))));
    }
    void judge(unsigned back, std::int64_t from, std::int64_t held) {
        if (last_call_ == 0) return;
        const std::int64_t period = std::max(ticks(rate()), held);
        const bool blocked = now_ - from >= kFrequency / 10'000;
        if (l_.old_wait) {
            in_flight_.waited(now_ - last_call_, period, blocked);
        } else {
            in_flight_.waited(now_ - last_call_, period, blocked, back, ms(l_.gpu_ms));
        }
    }
    void wait_as_vulkan(std::int64_t moment, std::int64_t held) {
        const unsigned depth = in_flight_.depth();
        const unsigned back = in_flight_.back(moment != 0, present_queue());
        const std::uint64_t id = id_ >= first_id_ + back ? id_ - back : 0u;
        if (id == 0u) return;
        const std::int64_t from = now_;
        wait_shown(id, kFrequency / 10);
        if (!l_.old_wait || (back == depth && id != relaxed_)) judge(back, from, held);
    }
    // What the display showed since: DXGI's frame statistics give the newest (with its moment, where refreshes lie
    // between, by the grid's period), Vulkan's present timing every one.
    void report() {
        std::int64_t vblank = 0, period = 0;
        const std::int64_t grid_period = grid(vblank, period) ? period : 0;
        for (std::uint64_t id = reported_ + 1u; id <= id_; ++id) {
            if (moment_of(id) == 0) break;
            reported_ = id;
            if (!dxgi()) {
                question_.shown(id, moment_of(id));
                model_.displayed(id, moment_of(id), ticks(kind_.mode_hz));
            }
        }
        if (!dxgi() || reported_ == 0u) return;
        const std::int64_t at = moment_of(reported_);
        const auto since = std::llround((monitor_.last - static_cast<double>(at)) / monitor_.period);
        if (at == 0 || (since != 0 && grid_period <= 0)) return;
        question_.shown(reported_, at);
        if (grid_period > 0) model_.displayed(reported_, at, grid_period);
    }

    void list(std::int64_t arrived, std::int64_t step) {
        const unsigned frames = interpolates() ? interpolated_frames_per_game_frame(rate()) : 0u;
        if (frames != schedule_.configured()) schedule_.configure(frames, now_);
        if (!interpolates()) {
            // Its frame alone, at once.
            (void)schedule_.supersede();
            schedule_.forget();
            present(0, static_cast<double>(step), ms(l_.draw_ms));
            return;
        }
        if (schedule_.waiting()) begin();
        schedule_.start(now_, arrived, step, false);
        if (schedule_.waiting()) {
            waiting_step_ = step;
        } else {
            playing_step_ = step;
        }
    }
    void begin() {
        (void)schedule_.supersede();
        schedule_.begin_waiting(now_);
        playing_step_ = waiting_step_;
    }
    void serve(std::int64_t moment) {
        while (schedule_.busy() && schedule_.slot_due() <= moment && now_ < moment + kFrequency) {
            const std::int64_t due = schedule_.slot_due();
            until(due + (now_ < due ? ms(chance(0.0, 0.03)) : 0));
            SchedulePicture picture = schedule_.next(now_, false);
            if (picture.kind == SchedulePicture::Kind::Begin) {
                begin();
                picture = schedule_.next(now_, false);
            }
            const bool generated = picture.kind == SchedulePicture::Kind::Generated;
            if (!generated && picture.kind != SchedulePicture::Kind::Frame) {
                if (schedule_.slot_due() == due) break;
                continue;
            }
            const std::int64_t work = ms(l_.draw_ms * chance(0.67, 1.33));
            present(picture.slot, static_cast<double>(playing_step_) + (generated ? picture.t : 1.0) * kStep, work);
            if (generated) schedule_.generated_drawn(static_cast<std::uint64_t>(work), true);
        }
    }

    Launch l_;
    std::mt19937 random_;
    MonitorKind kind_;
    SimMonitor monitor_;
    VblankFit clock_{kFrequency};
    OldVblankClock old_clock_;
    DisplayModel model_;
    FrameSchedule schedule_;
    RefreshQuestion question_;
    PresentsInFlight in_flight_;
    std::uint64_t first_id_ = 1u;  // the swap chain's first present
    std::int64_t begin_ = 0, play_ = 0, end_ = 0;  // the launch, the first step in play, the end
    std::int64_t now_ = 0;
    std::int64_t gpu_free_ = 0;
    std::int64_t moved_ = 0;
    double rate_hz_ = 0.0;
    double asked_hz_ = 0.0;
    std::int64_t rate_read_ = 0;
    bool ask_ = true;
    bool variable_ = false;
    double probe_hz_ = 0.0;
    std::int64_t last_paced_ = 0;
    std::int64_t last_call_ = 0;
    std::int64_t last_present_ = 0;
    std::uint64_t id_ = 0u;
    std::uint64_t reported_ = 0u;
    std::uint64_t relaxed_ = 0u;
    std::uint64_t wakes_ = 0u;
    unsigned thirty_ = 0u;
    std::size_t still_presents_ = 0u;
    std::array<std::pair<std::uint64_t, std::int64_t>, 64> shown_{};
    std::array<double, 64> content_{};
    std::int64_t playing_step_ = 0;
    std::int64_t waiting_step_ = 0;
    std::int64_t counted_from_ = std::numeric_limits<std::int64_t>::max();
    std::int64_t counted_to_ = 0;
    std::size_t shown_count_ = 0u;
    std::vector<double> delays_;
};

// 2.0.0's rules on the same launch.
Launch before(Launch launch) {
    launch.old_rate = launch.old_wait = launch.old_idle = true;
    return launch;
}

std::string text(const Launch& l) {
    char out[256];
    std::snprintf(out, sizeof(out), "%s, %s %.0f Hz%s, %s, limit %.0f, start at %.1f a second for %.1f s, %d held, seed %u", name(l.api),
                  l.monitor.variable ? "variable" : "fixed", l.monitor.true_hz, l.first_missed ? " (a vblank missed at the start)" : "",
                  l.screen == Screen::Menu ? "menu" : "play", static_cast<double>(l.limit), l.start_hz, l.start_s, l.hold, l.seed);
    return out;
}
std::string figure(double v) {
    char out[32];
    std::snprintf(out, sizeof(out), "%.1f", v);
    return out;
}

// The full rate of a monitor for the pictures: its own, or the cap a proven variable one is held under (1/3600 s more
// than its period, variable_refresh.h).
double full_rate(const MonitorKind& monitor, bool variable) {
    return variable ? variable_refresh_cap_hz(1.0 / monitor.mode_hz, kStartMarginSeconds) : monitor.true_hz;
}

struct Tally {
    int launches = 0, slow_before = 0;
    double least = 1e9, least_before = 1e9;
};

// One launch: at the monitor's full rate with today's rules; 2.0.0's are counted.
void launch(const Launch& l, Tally& tally) {
    const Outcome now = Game(l).run();
    const Outcome was = Game(before(l)).run();
    const double full = full_rate(l.monitor, now.variable);
    check(now.shown_hz >= full - 1.5, text(l) + ": " + figure(now.shown_hz) + " a second of " + figure(full));
    check(now.rate_hz >= full - 0.5, text(l) + ": the rate taken is " + figure(now.rate_hz));
    // A menu's presents come unevenly and prove nothing: one reached while the proof still runs may leave it open, at the
    // monitor's own rate.
    check(now.variable == l.monitor.variable || (!now.variable && l.screen == Screen::Menu),
          text(l) + (now.variable ? ": taken for variable" : ": a variable display not known for one"));
    ++tally.launches;
    tally.slow_before += was.shown_hz < 0.75 * full ? 1 : 0;
    tally.least = std::min(tally.least, now.shown_hz);
    tally.least_before = std::min(tally.least_before, was.shown_hz);
}
void say(const char* what, const Tally& tally) {
    std::printf("%s: %d launches; 2.0.0's rules: %d under three quarters of the rate, the least %.0f a second; now: none, the least %.0f\n", what,
                tally.launches, tally.slow_before, tally.least_before, tally.least);
}

// 165 Hz: a variable monitor and a fixed one whose second vblank was missed, every renderer, play and menus, from every
// rate of a start.
void test_start_rates() {
    for (const bool variable : {true, false}) {
        for (const Api api : {Api::Direct3D12, Api::Direct3D11, Api::Vulkan, Api::VulkanWaits, Api::VulkanRelaxed}) {
            Tally tally;
            for (const Screen screen : {Screen::Play, Screen::Menu}) {
                for (const double start : {30.0, 45.0, 60.0, 75.0, 82.5, 100.0, 120.0, 144.0, 165.0}) {
                    Launch l;
                    l.monitor.variable = variable;
                    l.first_missed = !variable;
                    l.api = api;
                    l.screen = screen;
                    l.start_hz = start;
                    l.start_s = 2.0 + start / 40.0;
                    l.seed = static_cast<unsigned>(start * 10.0);
                    launch(l, tally);
                }
            }
            say((std::string(name(api)) + (variable ? ", 165 Hz variable" : ", 165 Hz fixed, a vblank missed at the start")).c_str(), tally);
            check(tally.slow_before >= tally.launches / 4, std::string(name(api)) + ": 2.0.0's rules show the fault on this monitor");
        }
    }
}

// Launches at random: the monitor, the renderer, the start's rate and length, the compositor's hold, missed vblanks.
void test_random_starts() {
    std::mt19937 random(20261226u);
    Tally tally;
    for (int i = 0; i < 60; ++i) {
        constexpr double kRates[]{120.0, 143.86, 165.0, 239.76};
        Launch l;
        const double rate = kRates[random() % 4u];
        l.monitor = {std::floor(rate + 0.2), rate, random() % 2u == 0u};
        l.api = static_cast<Api>(random() % 5u);
        l.screen = random() % 2u == 0u ? Screen::Play : Screen::Menu;
        l.start_hz = 30.0 + static_cast<double>(random() % 1350u) / 10.0;
        l.start_s = 1.0 + static_cast<double>(random() % 80u) / 10.0;
        l.hold = l.monitor.variable ? 0 : static_cast<int>(random() % 2u);
        l.gpu_ms = 1.2;
        l.first_missed = random() % 2u == 0u;
        l.seed = random();
        launch(l, tally);
    }
    say("random starts", tally);
}

// The guard over the kind of fault, not the one case: whatever a launch's start ran at, every renderer's rules end at the
// monitor's own rate or the player's limit, on every fixed and variable monitor from 60 to 540 Hz, in play and menus. A
// loop that takes a figure of the game's own output (its rate, its waits, the refreshes it drives) for the display's ends
// somewhere else.
void test_every_monitor() {
    constexpr double kMonitors[]{60.0 / 1.001, 60.0, 75.0, 90.0, 100.0, 120.0, 143.86, 144.0, 165.0, 175.0, 200.0, 240.0, 280.0, 360.0, 480.0, 540.0};
    constexpr double kStarts[]{30.0, 45.0, 60.0, 75.0, 90.0, 120.0, 144.0, 240.0};
    constexpr float kLimits[]{0.0f, 0.0f, 0.0f, 60.0f, 120.0f, kUnlimitedFrameRate};
    std::vector<Launch> launches;
    unsigned n = 0u;
    for (const double rate : kMonitors) {
        for (const bool variable : {false, true}) {
            for (const Api api : {Api::Direct3D12, Api::Direct3D11, Api::Vulkan, Api::VulkanWaits, Api::VulkanRelaxed}) {
                for (const double start : kStarts) {
                    if (start > rate) continue;
                    ++n;
                    Launch l;
                    l.monitor = {std::floor(rate + 0.2), rate, variable};
                    l.api = api;
                    l.start_hz = start;
                    l.start_s = 1.0 + 0.7 * static_cast<double>(n % 7u);
                    l.screen = n % 3u == 0u ? Screen::Menu : Screen::Play;
                    l.limit = kLimits[n / 3u % 6u];
                    l.first_missed = n % 2u == 0u;
                    // A card and a processor with room for the monitor's rate: the loops are asked, not the machine.
                    l.gpu_ms = std::min(1.2, 250.0 / rate);
                    l.draw_ms = std::min(1.0, 200.0 / rate);
                    l.seed = n;
                    launches.push_back(l);
                }
            }
        }
    }
    std::vector<Outcome> outcomes(launches.size());
    const auto side_by_side = [&](auto&& what) {
        std::atomic<std::size_t> next{0u};
        std::vector<std::thread> threads;
        for (unsigned t = std::clamp(std::thread::hardware_concurrency(), 1u, 8u); t != 0u; --t) {
            threads.emplace_back([&] {
                for (std::size_t i = next++; i < launches.size(); i = next++) what(i);
            });
        }
        for (std::thread& thread : threads) thread.join();
    };
    std::vector<std::unique_ptr<Game>> games(launches.size());
    Game::say_loading(true);
    side_by_side([&](std::size_t i) {
        games[i] = std::make_unique<Game>(launches[i]);
        games[i]->load(false);
    });
    Game::say_loading(false);
    side_by_side([&](std::size_t i) { outcomes[i] = std::exchange(games[i], nullptr)->play(false); });
    double least = 1.0;
    for (std::size_t i = 0u; i < launches.size(); ++i) {
        const Launch& l = launches[i];
        const Outcome& o = outcomes[i];
        const double full = full_rate(l.monitor, o.variable);
        const bool limited = l.limit > 0.0f && static_cast<double>(l.limit) < full;
        // On a fixed monitor a limit above the game's own 60 is a whole number of refreshes (vblanks_per_slot).
        const double wanted = !limited ? full : o.variable || l.limit < 61.0f ? static_cast<double>(l.limit)
                                              : l.monitor.true_hz / static_cast<double>(vblanks_per_slot(l.monitor.true_hz, l.limit));
        least = std::min(least, o.shown_hz / wanted);
        check(o.shown_hz >= 0.985 * wanted && o.shown_hz <= 1.015 * wanted, text(l) + ": " + figure(o.shown_hz) + " a second, not " + figure(wanted));
        check(std::abs(o.rate_hz - full) <= 0.01 * full, text(l) + ": the display's rate taken for " + figure(o.rate_hz));
        check(l.monitor.variable || !o.variable, text(l) + ": taken for a variable display");
    }
    std::printf("every monitor from 60 to 540 Hz: %zu launches, the least at %.1f %% of the monitor's rate or the limit\n", launches.size(), 100.0 * least);
}

// The player's limits, with pictures between and without, and VSync off: what each gives on 165 Hz whatever the start.
void test_limits() {
    struct Case {
        float limit;
        bool vsync;
        double variable_hz, fixed_hz;
    };
    const double cap = full_rate({}, true);
    // On the fixed one a limit of 120 is every second refresh (vblanks_per_slot: a whole number of them), as in 2.0.0.
    constexpr Case kCases[]{{30.0f, true, 30.0, 30.0},   {60.0f, true, 60.0, 60.0},    {120.0f, true, 120.0, 82.5},
                            {165.0f, true, 0.0, 165.0}, {kUnlimitedFrameRate, true, 0.0, 165.0}, {0.0f, true, 0.0, 165.0},
                            {60.0f, false, 60.0, 60.0}};
    for (const Case& c : kCases) {
        for (const bool variable : {true, false}) {
            for (const Api api : {Api::Direct3D12, Api::Vulkan}) {
                for (const double start : {40.0, 75.0, 165.0}) {
                    Launch l;
                    l.monitor.variable = variable;
                    l.first_missed = !variable;
                    l.api = api;
                    l.limit = c.limit;
                    l.vsync = c.vsync;
                    l.start_hz = start;
                    const Outcome o = Game(l).run();
                    const double wanted = !variable ? c.fixed_hz : c.variable_hz > 0.0 ? c.variable_hz : cap;
                    check(std::abs(o.shown_hz - wanted) <= 1.5, text(l) + (c.vsync ? "" : ", VSync off") + ": " + figure(o.shown_hz) + " a second, not " + figure(wanted));
                }
            }
        }
    }
}

// Where 2.0.0 ran at the monitor's rate it is as it was: the rate, the time to the display and how even it is.
void test_same_as_before() {
    for (const double rate : {60.0 / 1.001, 60.0, 120.0, 144.0, 165.0, 240.0}) {
        for (const Api api : {Api::Direct3D12, Api::Vulkan, Api::VulkanWaits}) {
            for (const float limit : {0.0f, 60.0f, 30.0f}) {
                for (const bool vsync : {true, false}) {
                    Launch l;
                    l.monitor = {std::floor(rate), rate, false};
                    l.api = api;
                    l.limit = limit;
                    l.vsync = vsync;
                    l.gpu_ms = 1.5;
                    l.start_hz = 60.0;
                    const Outcome now = Game(l).run();
                    const Outcome was = Game(before(l)).run();
                    const std::string what = text(l) + (vsync ? "" : ", VSync off") + ": " + figure(now.shown_hz) + " a second and " + figure(now.delay_ms) +
                                             " ms, in 2.0.0 " + figure(was.shown_hz) + " and " + figure(was.delay_ms);
                    check(std::abs(now.shown_hz - was.shown_hz) <= 0.5, what);
                    check(now.delay_ms <= was.delay_ms + 0.3 && now.uneven_ms <= was.uneven_ms + 0.3, what);
                }
            }
        }
    }
}

// A menu over the paused game, pictures shown a second in 2.0.0 and now, by the display's rate, the limit and the state. A
// 60 Hz display, a limit of 60 or less, frame generation (the game's own 60 presented, render_config.h
// presented_max_fps), VSync off and a phone are as they were; every other one is at the slots' rate, within its limit.
void test_menu_table() {
    struct State {
        const char* name;
        bool vsync, phone, generation;
    };
    constexpr State kStates[]{{"menu", true, false, false}, {"menu, VSync off", false, false, false}, {"menu, frame generation", true, false, true}, {"phone's menu", true, true, false}};
    constexpr float kLimits[]{0.0f, 30.0f, 60.0f, 120.0f, kUnlimitedFrameRate};
    std::printf("a menu's pictures a second, 2.0.0's -> now (the display's own rate | limit 30 | 60 | 120 | unlimited)\n");
    for (const State& state : kStates) {
        for (const double rate : {60.0 / 1.001, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0}) {
            std::printf("  %-23s %6.2f Hz:", state.name, rate);
            for (const float limit : kLimits) {
                Launch l;
                l.monitor = {std::floor(rate), rate, false};
                l.api = state.phone ? Api::VulkanWaits : Api::Direct3D12;
                l.screen = Screen::Menu;
                l.vsync = state.vsync;
                l.phone = state.phone;
                l.limit = state.generation ? 60.0f : limit;
                l.gpu_ms = 1.0;
                l.start_hz = 60.0;
                Launch old = l;
                old.old_idle = true;
                const Outcome now = Game(l).run(), was = Game(old).run();
                std::printf(" %5.1f -> %5.1f |", was.shown_hz, now.shown_hz);
                const std::string what = std::string(state.name) + ", " + text(l) + ": " + figure(now.shown_hz) + " a second, in 2.0.0 " + figure(was.shown_hz);
                const bool limited = l.limit > 0.0f && std::isfinite(l.limit);
                const double slots = !limited ? rate : l.vsync ? rate / static_cast<double>(vblanks_per_slot(rate, l.limit)) : static_cast<double>(l.limit);
                if ((state.phone || !l.vsync) && slots > 61.0 && (l.vsync || l.limit != kUnlimitedFrameRate)) {
                    // The game's own and every second of the slots between: 2.0.0's, at its best (a present that ended
                    // after its slot lost it one more, by the phase of a launch: 60 to 90 at 90 Hz).
                    const double most = std::min(slots, 60.0 * (1.0 + std::ceil((slots / 60.0 - 1.0) / 2.0)));
                    check(now.shown_hz >= was.shown_hz - 1.0 && now.shown_hz <= most + 1.0, what);
                } else if (state.phone || state.generation || !l.vsync || rate < 61.0 || (l.limit > 0.0f && l.limit < 61.0f)) {
                    check(std::abs(now.shown_hz - was.shown_hz) <= 0.01 * was.shown_hz + 0.5, what);
                } else {
                    check(std::abs(now.shown_hz - slots) <= 1.0 && now.shown_hz >= was.shown_hz - 0.5, what);
                }
            }
            std::printf("\n");
        }
    }
}

// The window moves to a monitor of another rate, or its mode changes: the new one's full rate.
void test_moves() {
    const MonitorKind sixty{60.0, 60.0, false}, tv{59.0, 60.0 / 1.001, false}, fast{165.0, 165.0, true}, fixed{165.0, 165.0, false}, most{240.0, 240.0, false};
    const MonitorKind moves[][2]{{sixty, fast}, {fast, sixty}, {sixty, fixed}, {fixed, tv}, {fast, most}, {most, fast}, {tv, most}};
    for (const auto& move : moves) {
        for (const Api api : {Api::Direct3D12, Api::Direct3D11, Api::Vulkan, Api::VulkanWaits}) {
            Launch l;
            l.monitor = move[0];
            l.second = move[1];
            l.moved_at_s = 9.0;
            l.start_s = 3.0;
            l.play_s = 20.0;
            l.gpu_ms = 1.5;
            l.api = api;
            const Outcome o = Game(l).run();
            const double full = full_rate(move[1], o.variable);
            check(o.shown_hz >= full - 1.5 && std::abs(o.rate_hz - full) <= 0.5 && o.variable == move[1].variable,
                  text(l) + ", then " + figure(move[1].true_hz) + " Hz: " + figure(o.shown_hz) + " a second at " + figure(o.rate_hz));
        }
    }
}

// The wait for a picture shown (renderer_vk.cpp) with the rate right: the swap chain made again, a picture held by the
// compositor, and the user's case, 165 Hz with present_queue() != 0 and moment == 0 (a menu on NVIDIA's driver).
void test_present_wait() {
    Launch l;
    l.start_hz = 75.0;
    l.gpu_ms = 1.5;
    l.screen = Screen::Menu;
    l.api = Api::Vulkan;
    Outcome o = Game(l).run();
    check(o.shown_hz >= 164.0 && o.depth == 1u, "165 Hz, present_queue() != 0, moment == 0: " + figure(o.shown_hz) + " a second, " + std::to_string(o.depth) + " in flight");
    l.hold = 1;
    o = Game(l).run();
    check(o.shown_hz >= 164.0 && o.depth == 2u, "the same, each picture held a refresh: " + figure(o.shown_hz) + " a second, " + std::to_string(o.depth) + " in flight");

    // Late frames shown at once where the driver can, in a window the system composes: at half the rate every present is
    // a late one, and 2.0.0 judged no wait for such.
    l.remade_at_s = 8.0;
    l.api = Api::VulkanRelaxed;
    Launch old = l;
    old.old_wait = true;
    o = Game(l).run();
    const Outcome half = Game(old).run();
    check(half.shown_hz < 90.0, "2.0.0's waits held such a menu at half the rate: " + figure(half.shown_hz));
    check(o.shown_hz >= 164.0 && o.depth == 2u, "late frames at once, the swap chain made again: " + figure(o.shown_hz) + " a second, " + std::to_string(o.depth) + " in flight");

    // A picture on the slot clock waits two back: held two refreshes by the compositor that is one too few.
    l.screen = Screen::Play;
    l.api = Api::VulkanWaits;
    l.hold = 2;
    l.gpu_ms = 2.5;
    l.monitor = {240.0, 240.0, false};
    old = l;
    old.old_wait = true;
    o = Game(l).run();
    const Outcome third = Game(old).run();
    check(third.shown_hz < 170.0, "2.0.0's waits two back held 240 a second at " + figure(third.shown_hz));
    check(o.shown_hz >= 238.5 && o.depth == 3u, "240 Hz, two refreshes held: " + figure(o.shown_hz) + " a second, " + std::to_string(o.depth) + " in flight");
    // A swap chain of three images, 2.0.0's: the display has all of them.
    l.images = 3u;
    o = Game(l).run();
    check(o.shown_hz < 170.0, "with three images the same stood at " + figure(o.shown_hz));
    for (const double hz : {144.0, 165.0, 240.0}) {
        for (const Api api : {Api::Vulkan, Api::VulkanWaits}) {
            Launch two;
            two.monitor = {hz, hz, false};
            two.api = api;
            two.hold = 2;
            two.gpu_ms = 1.0;
            two.play_s = 30.0;
            const Outcome four = Game(two).run();
            two.images = 3u;
            const Outcome three = Game(two).run();
            check(four.shown_hz >= hz - 1.5 && three.shown_hz < 0.7 * hz, text(two) + ": " + figure(four.shown_hz) + " a second with four images, " + figure(three.shown_hz) + " with three");
        }
    }
}

// The system begins to hold every picture a refresh longer in the middle of play (a window it composes again), for good or
// for three seconds. 2.0.0 kept the display lead of the start until the screen was next covered: no present reached the
// slot after the one before it, and 165 Hz showed 78 to 80 pictures a second, whatever the renderer.
void test_held_longer() {
    double least = 1e9;
    for (const double hz : {120.0, 144.0, 165.0, 240.0}) {
        for (const Api api : {Api::Direct3D12, Api::Direct3D11, Api::Vulkan, Api::VulkanWaits}) {
            for (const int hold : {0, 1}) {
                for (const double seconds : {3.0, 1e9}) {
                    Launch l;
                    l.monitor = {hz, hz, false};
                    l.api = api;
                    l.hold = hold;
                    l.gpu_ms = 1.5;
                    l.longer_at_s = l.start_s + 3.0;
                    l.longer_to_s = l.longer_at_s + seconds;
                    const Outcome o = Game(l).run();
                    least = std::min(least, o.shown_hz / hz);
                    check(o.shown_hz >= hz - 1.5, text(l) + ", held one longer in play: " + figure(o.shown_hz) + " a second");
                }
            }
        }
    }
    std::printf("held a refresh longer from the third second of play on: the least %.1f %% of the monitor's rate\n", least * 100.0);
}

// Pictures that fill most of a refresh, the card's or the render thread's work: each is made in time when it starts a
// refresh sooner, and the lead goes there in play too; and once more when the compositor then holds pictures a refresh
// longer. 2.0.0's stayed: 134 of 165 with 5 ms on the card, 153 of 240 with 3.5 ms, on Vulkan; 78 and 101 after the hold.
void test_full_slots() {
    struct Work {
        double hz, draw_ms, gpu_ms;
    };
    for (const Work w : {Work{144.0, 1.2, 5.0}, Work{144.0, 5.0, 1.0}, Work{165.0, 1.2, 5.0}, Work{240.0, 1.2, 2.5}, Work{240.0, 1.2, 3.5}, Work{240.0, 3.0, 1.0}}) {
        for (const Api api : {Api::Direct3D12, Api::Vulkan}) {
            for (const int hold : {0, 1, 2}) {  // 2: none, and one refresh from the fifteenth second of play on
                Launch l;
                l.monitor = {w.hz, w.hz, false};
                l.api = api;
                l.hold = hold % 2;
                l.longer_at_s = hold == 2 ? l.start_s + 15.0 : 0.0;
                l.draw_ms = w.draw_ms;
                l.gpu_ms = w.gpu_ms;
                l.play_s = 40.0;
                const Outcome o = Game(l).run();
                check(o.shown_hz >= w.hz - 1.5, text(l) + (hold == 2 ? ", one longer in play, " : ", ") + figure(w.draw_ms) + " ms drawn, " + figure(w.gpu_ms) + " on the card: " + figure(o.shown_hz) + " a second");
            }
        }
    }
}

// What the FPS counter says with frame generation: every picture on the screen, not the game's own presents alone (the
// counter stayed at 60 where the screen showed 120, 180 or 240 with DLSS, and 120 with AMD's).
struct Shown { double presents, shown; };
Shown shown_after(double seconds, double presents_hz, unsigned (*pictures)(int present, double at)) {
    constexpr std::int64_t kTicks = 10'000'000;
    galaxy::render::PresentRate rate;
    const int count = static_cast<int>(seconds * presents_hz);
    for (int i = 0; i <= count; ++i) {
        const double at = i / presents_hz;
        (void)rate.note(1 + static_cast<std::int64_t>(at * kTicks), kTicks, pictures(i, at));
    }
    return {rate.presents_hz(), rate.shown_hz()};
}
void test_shown_rate() {
    using galaxy::render::pictures_per_present;
    const auto near = [](double a, double b) { return std::abs(a - b) < 0.75; };
    check(pictures_per_present(false, true, false, 4u) == 1u, "generation off: one picture a present, whatever the library last said");
    check(pictures_per_present(true, false, false, 4u) == 1u && pictures_per_present(true, false, true, 1u) == 1u, "a menu or a load: one picture a present at once");
    check(pictures_per_present(true, true, true, 1u) == 2u, "AMD's frame generation shows two");
    check(pictures_per_present(true, true, false, 0u) == 1u, "a library that reports none showed the game's own");
    Shown s = shown_after(3.2, 60.0, [](int, double) { return pictures_per_present(true, true, false, 2u); });
    check(near(s.presents, 60.0) && near(s.shown, 120.0), "2x: " + figure(s.shown));
    s = shown_after(3.2, 60.0, [](int, double) { return pictures_per_present(true, true, false, 3u); });
    check(near(s.shown, 180.0), "3x: " + figure(s.shown));
    s = shown_after(3.2, 60.0, [](int, double) { return pictures_per_present(true, true, false, 4u); });
    check(near(s.shown, 240.0), "4x: " + figure(s.shown));
    s = shown_after(3.2, 60.0, [](int, double) { return pictures_per_present(true, true, true, 1u); });
    check(near(s.shown, 120.0), "AMD's: " + figure(s.shown));
    s = shown_after(3.2, 60.0, [](int i, double) { return pictures_per_present(true, true, false, i % 2 == 0 ? 2u : 3u); });
    check(near(s.shown, 150.0), "dynamic, two and three by turns: " + figure(s.shown));
    s = shown_after(3.2, 144.0, [](int, double) { return pictures_per_present(false, true, false, 4u); });
    check(near(s.presents, 144.0) && near(s.shown, 144.0), "off, with the game's own in-between pictures: " + figure(s.shown));
    // Generation begins half way through a second: that second holds 30 presents of one picture and 30 of two, never 60 of two.
    s = shown_after(1.01, 60.0, [](int, double at) { return pictures_per_present(true, at >= 0.5, false, 2u); });
    check(s.shown > 85.0 && s.shown < 95.0, "a second in which generation starts: " + figure(s.shown));
}

}  // namespace

int main() {
    test_start_rates();
    test_random_starts();
    test_every_monitor();
    test_limits();
    test_same_as_before();
    test_menu_table();
    test_moves();
    test_present_wait();
    test_held_longer();
    test_full_slots();
    test_shown_rate();
    if (failures == 0) std::printf("present pacing: every check passed\n");
    return failures == 0 ? 0 : 1;
}
