// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of the frame schedule (frame_schedule.h, I-016) on simulated displays: the game's 60 steps a second shown at
// present rates that are and are not multiples of 60, with the display's vblanks timed and not, an unlimited rate and a
// variable refresh. The motion is even when every picture shows the game's time a constant delay before its slot
// (content time linear in present time); the slots of a timed display are its vblanks. A sequence starts when its list
// arrives, its reference its own step's moment plus the step clock's delay (I-004), and a slot before that reference
// shows the sequence before at its own t, never the frame before early (N-1084). The governors, a stall and the walk's
// history pairing are tested on their own.
#include "galaxy/render/frame_schedule.h"
#include "galaxy/render/frame_interpolation.h"

#include "core/fade_stencil.h"
#include "galaxy/render/detail_governor.h"

#include <nebula_game_api.h>

#include "galaxy/frame_phase.h"
#include "galaxy/game_step.h"
#include "galaxy/precise_wait.h"
#include "galaxy/render/display_wait.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/resolution_governor.h"
#include "galaxy/render/variable_refresh.h"
#include "galaxy/step_lock.h"
#include "galaxy/vsync_grid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

using galaxy::kGameStepRate;
using namespace galaxy::render;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

// The clock's ticks a second, as Windows' performance counter.
constexpr std::int64_t kFrequency = 10'000'000;
// One game step.
constexpr double kStep = static_cast<double>(kFrequency) / kGameStepRate;

struct SimDisplay final : ScheduleDisplay {
    double rate = 120.0;
    bool vsync_on = true;
    bool timed = true;             // the vblanks are timed, pictures show whole from a refresh on
    bool variable = false;         // the refreshes follow the presents: the pacer's clock, at most `cap` hertz
    double cap = 0.0;
    bool tearing = false;          // VSync off, a tearing swap chain on a display of no known kind
    // FrameSchedule's question (ScheduleDisplay::shows_when_presented), without `override`: the file builds against 2.0.2,
    // which has no such question, for its figures.
    bool shows_when_presented() const { return variable || tearing; }
    std::int64_t vblank0 = 12'345;
    std::int64_t period = kFrequency / 120;
    // The period as the platform reads it: a tick short every second read, from the latest vblank before `now` (DWM's
    // timing: 41667 and 41668 ticks at 240 Hz, R-009). `now`: the render loop's clock (run).
    bool period_read_short = false;
    mutable unsigned period_reads = 0u;
    std::int64_t now = 0;
    double gpu_ms = 0.0;
    bool temporal = false;
    bool bench = false;
    unsigned suspended = 0;
    unsigned resets = 0;
    DisplayModel* model = nullptr;  // the display model's answers (G2.3.1); none: the platform gives none
    unsigned queue = 0u;            // the presents ask no time and a queue this deep paces them (Direct3D's: 1)
    // G2.5, the arbiter's inputs. With `full_gpu_ms` the GPU's time for a generated picture follows dynamic resolution
    // (the share's area, the renderer's own ResolutionGovernor fed the arbiter's budget each sequence) and the clock:
    // `idle_rise` times longer while the arbiter runs fewer generated pictures than `configured` (a GPU whose time rises
    // as it idles: its clock falls with its load, P-315), `spike_ms` while `spike` (a loading screen's low clock).
    bool dynres = false;
    unsigned floor16 = 8u;
    double full_gpu_ms = 0.0;
    double idle_rise = 1.0;
    double spike_ms = 0.0;
    bool spike = false;
    unsigned configured = 0u;
    const FrameSchedule* schedule = nullptr;
    ResolutionGovernor governor;
    double budget_ms = -1.0;
    double headroom = 0.0;
    double ahead = 0.0;       // G10.6: the forecast ten seconds on, and the device's light threshold (0: not known)
    double light = 0.0;
    bool late_path = false;   // --diagnostics arbiter-late
    int mode = -1;                // Android's game mode (G10.9)
    bool ignore_battery = false;  // --diagnostics battery-ignored
    unsigned ceiling = 16u;       // the ceiling the arbiter gave, and how often
    unsigned ceilings = 0u;
    bool old_path = false;
    unsigned resolution_changes = 0u;     // the governor's steps taken
    unsigned sixteenths_at_k_fall = 0u;   // the resolution when the schedule first ran fewer than `configured`

    ScheduleSettings settings() const override { return {rate, vsync_on}; }
    bool display_time(std::int64_t present, std::int64_t& shown) const override {
        shown = 0;
        return model != nullptr && model->display_time(present, shown);
    }
    bool last_shown(ShownPicture& picture) override { return model != nullptr && model->take_shown(picture); }
    unsigned present_queue() const override { return queue; }
    bool queue_time(std::int64_t present, std::int64_t& shown) const override {
        shown = 0;
        return model != nullptr && model->queue_time(present, shown);
    }
    bool vblank_grid(std::int64_t& vblank, std::int64_t& grid) const override {
        if (!timed) return false;
        vblank = vblank0;
        grid = period;
        if (period_read_short) {
            vblank = vblank0 + std::max<std::int64_t>(0, now - vblank0) / period * period;
            grid -= (period_reads++ & 1u) != 0u ? 1 : 0;
        }
        return true;
    }
    bool variable_refresh(double& held) const override {
        held = variable ? cap : 0.0;
        return variable;
    }
    double generated_gpu_ms() const override {
        if (full_gpu_ms <= 0.0) return gpu_ms;
        if (spike) return spike_ms;
        const double share = dynres ? static_cast<double>(governor.sixteenths()) / 16.0 : 1.0;
        const bool idle = schedule != nullptr && std::min(schedule->gpu_cap(), configured) < configured;
        return full_gpu_ms * share * share * (idle ? idle_rise : 1.0);
    }
    bool resolution(unsigned& sixteenths, unsigned& floor) const override {
        sixteenths = dynres ? governor.sixteenths() : 16u;
        floor = dynres ? floor16 : 16u;
        return dynres;
    }
    void set_resolution_budget(double ms) override {
        budget_ms = ms;
        if (dynres && full_gpu_ms > 0.0) {
            if (sixteenths_at_k_fall == 0u && schedule != nullptr && std::min(schedule->gpu_cap(), configured) < configured) {
                sixteenths_at_k_fall = governor.sixteenths();
            }
            governor.set_floor(floor16);
            const unsigned before = governor.sixteenths();
            if (governor.update(generated_gpu_ms(), ms > 0.0 ? ms : 1000.0 / rate, 1000.0 / kGameStepRate) != before) {
                ++resolution_changes;
            }
        }
    }
    double thermal_headroom() const override { return headroom; }
    double thermal_ahead() const override { return ahead; }
    double thermal_light() const override { return light; }
    bool late_arbiter() const override { return late_path; }
    int game_mode() const override { return mode; }
    bool battery_ignored() const override { return ignore_battery; }
    void set_resolution_ceiling(unsigned sixteenths) override {
        ceiling = sixteenths;
        ++ceilings;
    }
    bool old_governors() const override { return old_path; }
    bool temporal_upscaling() const override { return temporal; }
    void suspend_temporal_upscaling(double) override { ++suspended; }
    void reset_generated_gpu_ms() override { ++resets; }
    bool benchmark() const override { return bench; }
};

// A display at `refresh` hertz, its present rate the same (VSync on, the frame rate at the refresh or above), its vblanks
// timed or a swap chain that tears.
SimDisplay display_at(double refresh, bool timed) {
    SimDisplay display;
    display.rate = refresh;
    display.timed = timed;
    display.vsync_on = timed;
    display.period = static_cast<std::int64_t>(std::llround(static_cast<double>(kFrequency) / refresh));
    return display;
}

struct Shown {
    SchedulePicture picture;
    std::int64_t step = 0;       // its frame's step moment
    std::int64_t reference = 0;  // its sequence's reference
    double lead = 0.0;
    unsigned generated = 0;      // its sequence's generated pictures
    int frame = 0;               // its list's index
    bool nearest = false;        // its sequence's frame shows at the slot nearest t = 1 (a clock not locked, PW3)
    // t at or past which its sequence shows its frame (FrameSchedule::frame_edge).
    [[nodiscard]] double edge() const { return nearest ? 1.0 - lead : 1.0 - 1e-3; }
    // A frame of a clock not locked, shown on the slot nearest its t = 1: off the line of the generated pictures by its
    // slot's distance from t = 1, half a slot at most.
    [[nodiscard]] bool edge_frame() const { return nearest && picture.kind == SchedulePicture::Kind::Frame; }
    // The game time it shows: the frame's own at t = 1, else t steps on from the step before.
    [[nodiscard]] double content() const {
        const double t = picture.kind == SchedulePicture::Kind::Frame ? 1.0 : picture.t;
        return static_cast<double>(step) + t * kStep;
    }
    // t of its slot on its own sequence's clock.
    [[nodiscard]] double slot_t() const {
        return static_cast<double>(picture.slot - reference) * kGameStepRate / static_cast<double>(kFrequency) + lead;
    }
};

// What RenderCore does as a list arrives: a sequence still waiting begins first (the playing one replaced), then the new
// one starts. With `alone` the playing one is replaced too, so the new one begins at once.
void arrive(FrameSchedule& schedule, std::int64_t now, std::int64_t arrived, std::int64_t step, bool alone,
            bool stopping = false) {
    if (schedule.waiting()) {
        (void)schedule.supersede();
        schedule.begin_waiting(now);
    }
    if (alone) {
        (void)schedule.supersede();
    }
    schedule.start(now, arrived, step, stopping);
}

// The render loop of RenderCore, on a simulated clock: each step asks for its present `present_late` after its moment
// (the cadence count) and hands its list over `late` after it; the playing sequence's slots are served up to each, the
// list's sequence starts (at once, or waiting for its reference), and the loop asks for a picture at once. A generated
// picture costs `cost` of the render thread's time. `rates`: the display's rate for each list in turn (a variable
// refresh), else the display's own.
struct Run {
    std::vector<Shown> shown;
    std::vector<std::int64_t> references;  // each sequence's reference as it began
    std::vector<std::int64_t> steps;       // each list's step moment
    std::vector<std::int64_t> displayed;   // with a swap chain: the refresh that showed each picture of `shown`
    std::vector<bool> hitched;             // with a swap chain: the picture's own work was a hitch (SimSwapChain::work)
    std::int64_t lead_most = 0;            // the largest display lead a picture was drawn with
    std::vector<std::int64_t> leads;       // the display lead each picture of `shown` was drawn with
    std::uint64_t superseded = 0;
};

// A flip-model swap chain on a SimDisplay's vblanks, as Direct3D's with frame latency 1 (renderer_d3d12.cpp
// present_to_swap_chain): a picture ready at `ready` is presented once the compositor took the one before it (the frame
// latency object's wait), at once, and shown at the first refresh after its present and `held` refreshes more, never
// with the one before. Each present's display reaches the model at a later present, as the frame statistics read after
// a present give the newest present shown by then. With `asks`, a swap chain that takes each present's time, as
// Vulkan's present timing (renderer_vk.cpp, G2.3.2), on the PC (held 0) and on Android's compositor (held 1): a picture
// is presented when ready, with no wait, and shown no sooner than the refresh at or after half a refresh before its slot.
// The render thread's time for a picture is `cost` (run), or with `work_most` any time from `cost` to it at random, and
// one picture in `hitch_every` takes `hitch_from` to `hitch_to` (a page fault, a pipeline made late); its wake for a
// slot is up to `wake_most` late (the timer's).
struct SimSwapChain {
    const SimDisplay& display;
    DisplayModel model{kFrequency};
    std::int64_t held = 0;
    bool asks = false;
    std::uint64_t id = 0;
    std::int64_t last_shown = 0;
    std::vector<std::pair<std::uint64_t, std::int64_t>> pending;  // presents not yet reported: id, shown
    std::mt19937 random{20261125u};
    std::int64_t work_most = 0;
    std::int64_t wake_most = 0;
    unsigned hitch_every = 0u;
    std::int64_t hitch_from = 0;
    std::int64_t hitch_to = 0;
    bool hitched = false;  // the last picture's work was a hitch

    std::int64_t work(std::int64_t cost) {
        hitched = hitch_every != 0u && std::uniform_int_distribution<unsigned>(1u, hitch_every)(random) == 1u;
        if (hitched) return std::uniform_int_distribution<std::int64_t>(hitch_from, hitch_to)(random);
        return work_most > cost ? std::uniform_int_distribution<std::int64_t>(cost, work_most)(random) : cost;
    }
    std::int64_t wake() { return wake_most > 0 ? std::uniform_int_distribution<std::int64_t>(0, wake_most)(random) : 0; }

    // Presents a picture drawn for `slot` (0: none), ready at `ready`: the moment the present call returns.
    std::int64_t present(std::int64_t slot, std::int64_t ready) {
        const std::int64_t period = display.period;
        // Frame latency 1: the object lets a present go once the one before it is taken for its refresh, a refresh before
        // that refresh (and the compositor's hold before it), not when it shows: the present then waits a refresh in
        // the queue behind it (as Direct3D 12's timeline shows at 240 Hz, R-008).
        const std::int64_t call = asks ? ready : std::max(ready, last_shown - (held + 1) * period);
        const std::int64_t first = display.vblank0 + ((call - display.vblank0) / period + 1) * period;
        std::int64_t shown = std::max(first + held * period, last_shown + period);
        if (asks && slot != 0) {
            const std::int64_t from = slot - period / 2 - display.vblank0;
            const std::int64_t asked =
                display.vblank0 + (from >= 0 ? (from + period - 1) / period : -(-from / period)) * period;
            shown = std::max(shown, asked);
        }
        std::size_t newest = pending.size();
        for (std::size_t i = 0; i < pending.size(); ++i) {
            if (pending[i].second <= call) newest = i;
        }
        if (newest != pending.size()) {
            model.displayed(pending[newest].first, pending[newest].second, period);
            pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(newest) + 1);
        }
        model.presented(++id, slot, ready, call, asks);
        pending.emplace_back(id, shown);
        last_shown = shown;
        return call;
    }
};

Run run(FrameSchedule& schedule, int frames, std::int64_t first_step, const std::vector<std::int64_t>& late,
        std::int64_t cost = kFrequency / 2000, bool with_step = true, std::uint64_t* waited = nullptr,
        double step_spacing = kStep, SimDisplay* display = nullptr, const std::vector<double>* rates = nullptr,
        SimSwapChain* chain = nullptr) {
    Run result;
    std::int64_t now = first_step;
    std::uint64_t waited_total = 0;
    int playing = -1;
    int waiting = -1;
    const auto record = [&](const SchedulePicture& picture) {
        const ScheduleSequence& s = schedule.sequence();
        result.shown.push_back({picture, s.step_qpc, s.frame_qpc, s.lead, s.generated, playing, s.nearest});
        result.lead_most = std::max(result.lead_most, schedule.display_lead());
        result.leads.push_back(schedule.display_lead());
        if (picture.kind == SchedulePicture::Kind::Generated) {
            const std::int64_t spent = chain != nullptr ? chain->work(cost) : cost;
            schedule.generated_drawn(static_cast<std::uint64_t>(spent), true);
            now += spent;
        } else if (chain != nullptr) {
            now += chain->work(cost);  // the frame's own walk
        }
        if (chain != nullptr) {
            // The present: the render thread waits for the swap chain's queue.
            now = std::max(now, chain->present(picture.flush ? 0 : picture.slot, now));
            result.displayed.push_back(chain->last_shown);
            result.hitched.push_back(chain->hitched);
        }
    };
    const auto begin = [&] {
        if (schedule.supersede()) ++result.superseded;
        if (display != nullptr) display->now = now;
        schedule.begin_waiting(now);
        playing = waiting;
        waiting = -1;
        result.references.push_back(schedule.sequence().frame_qpc);
    };
    const auto draw = [&] {
        if (display != nullptr) display->now = now;
        SchedulePicture picture = schedule.next(now, false);
        if (picture.kind == SchedulePicture::Kind::Begin) {
            begin();
            picture = schedule.next(now, false);
        }
        if (picture.kind == SchedulePicture::Kind::Generated || picture.kind == SchedulePicture::Kind::Frame) {
            record(picture);
        }
    };
    const auto serve = [&](std::int64_t until) {
        while (schedule.busy() && schedule.slot_due() <= until) {
            const std::int64_t due = schedule.slot_due();
            if (now < due) now = due + (chain != nullptr ? chain->wake() : 0);
            const std::size_t count = result.shown.size();
            draw();
            if (result.shown.size() == count && schedule.slot_due() == due && !schedule.waiting()) break;
        }
    };
    for (int k = 0; k < frames; ++k) {
        if (display != nullptr && rates != nullptr) {
            display->rate = (*rates)[static_cast<std::size_t>(k) % rates->size()];
        }
        const auto step = first_step + static_cast<std::int64_t>(std::llround(k * step_spacing));
        result.steps.push_back(step);
        // The step's present request, just after its moment: the cadence count only.
        const std::int64_t asked = step + kFrequency / 5000;
        serve(asked);
        now = std::max(now, asked);
        if (waited != nullptr) waited_total += *waited;
        schedule.note_step(asked, waited_total);
        // Its list, at the end of its work.
        const std::int64_t arrived = step + late[static_cast<std::size_t>(k) % late.size()];
        serve(arrived);
        now = std::max(now, arrived);
        if (schedule.waiting()) begin();
        if (display != nullptr) display->now = now;
        schedule.start(now, arrived, with_step ? step : 0, false);
        if (schedule.waiting()) {
            waiting = k;
        } else {
            playing = k;
            result.references.push_back(schedule.sequence().frame_qpc);
        }
        draw();
    }
    return result;
}

// After the first `skip` pictures: the spread of (content - slot), in ticks; whether the slots rise by at least `least`
// each; the largest time from a picture's content to its slot. Counted apart: a frame later than the delay, held at
// t = 1 until its list came; and a picture early, showing a moment after its slot's (N-1084: a slot between a frame's
// present and its arrival showed t = 0, the frame before), or a frame shown before its moment (on a clock not locked:
// before the slot nearest its t = 1). A frame on the slot nearest its t = 1 is off the generated pictures' line by
// design, by its slot's distance from t = 1: it counts in the lag, not the spread, and that distance is kept apart.
struct Evenness {
    double spread = 0.0;
    double lag_max = 0.0;
    std::size_t edge_frames = 0;  // frames shown on the slot nearest t = 1
    double edge_most = 0.0;       // the most such a frame's slot was from t = 1, in slots
    std::size_t edge_wrong = 0;   // such frames more than half a slot from t = 1
    bool rising = true;
    bool on_grid = true;
    std::size_t held = 0;
    std::size_t early = 0;
    bool frames_once = true;  // no list's frame shown twice
};

Evenness evenness(const Run& r, std::size_t skip, std::int64_t least, const SimDisplay* grid) {
    Evenness e;
    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    std::vector<int> frames_shown(r.steps.size() + 1u, 0);
    for (std::size_t i = 0; i < r.shown.size(); ++i) {
        const Shown& s = r.shown[i];
        if (s.picture.kind == SchedulePicture::Kind::Frame && s.frame >= 0 &&
            ++frames_shown[static_cast<std::size_t>(s.frame)] > 1) {
            e.frames_once = false;
        }
        if (i < skip) continue;
        if (i > skip && s.picture.slot - r.shown[i - 1].picture.slot < least) e.rising = false;
        if (grid != nullptr && (s.picture.slot - grid->vblank0) % grid->period != 0) e.on_grid = false;
        if (s.generated != 0u && !s.picture.flush) {
            const bool early_generated = s.picture.kind == SchedulePicture::Kind::Generated &&
                                         (s.picture.t > s.slot_t() + 1e-9 || s.picture.t == 0.0);
            const bool early_frame = s.picture.kind == SchedulePicture::Kind::Frame && s.slot_t() < s.edge() - 1e-9;
            if (early_generated || early_frame) {
                ++e.early;
                continue;
            }
        }
        const double late_edge = s.nearest ? 1.0 + s.lead : 1.0;
        if (s.picture.kind == SchedulePicture::Kind::Frame && s.picture.t > late_edge + 1e-3) {
            ++e.held;
            continue;
        }
        const double offset = s.content() - static_cast<double>(s.picture.slot);
        e.lag_max = std::max(e.lag_max, -offset);
        if (s.edge_frame() && !s.picture.flush && s.generated != 0u) {
            ++e.edge_frames;
            const double off = std::abs(s.slot_t() - 1.0) / (2.0 * s.lead);  // the lead: half a slot
            e.edge_most = std::max(e.edge_most, off);
            e.edge_wrong += off > 0.5 + 1e-6 ? 1u : 0u;
            continue;
        }
        low = std::min(low, offset);
        high = std::max(high, offset);
    }
    e.spread = high - low;
    return e;
}

void test_vblanks_per_slot() {
    check(vblanks_per_slot(120.0, 120.0) == 1, "120 Hz on 120: every vblank");
    check(vblanks_per_slot(240.0, 120.0) == 2, "120 Hz on 240: every second vblank");
    check(vblanks_per_slot(165.0, 120.0) == 2, "120 Hz on 165: every second vblank (82.5 Hz)");
    check(vblanks_per_slot(144.0, 144.0) == 1, "144 Hz on 144");
    check(vblanks_per_slot(240.0, 61.0) == 3, "the rate kept above 60: 80 Hz on 240, not 60");
    check(vblanks_per_slot(120.0, std::numeric_limits<double>::infinity()) == 1, "an unlimited rate: every vblank");
}

// Timed vblanks: every slot a vblank, never two pictures in one, and the content's time a constant delay before the
// slot (within the step delay's 0.1 ms steps), at every refresh rate above 60.
void test_timed_vblanks() {
    for (const double refresh : {120.0, 144.0, 165.0, 240.0}) {
        SimDisplay display = display_at(refresh, true);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(refresh), 0);
        const Run r = run(schedule, 600, kFrequency, {kFrequency / 500});  // 2 ms late, steady
        const Evenness e = evenness(r, r.shown.size() / 2, display.period, &display);
        char what[160];
        std::snprintf(what, sizeof what, "%.0f Hz timed: every slot a vblank", refresh);
        check(e.on_grid, what);
        std::snprintf(what, sizeof what, "%.0f Hz timed: one picture a vblank at most", refresh);
        check(e.rising, what);
        std::snprintf(what, sizeof what, "%.0f Hz timed: content time linear in present time (spread %.0f ticks)",
                      refresh, e.spread);
        check(e.spread <= kFrequency / 5000.0, what);
        // About the display's rate of pictures, all but the start's.
        const double seconds = 600.0 / kGameStepRate;
        std::snprintf(what, sizeof what, "%.0f Hz timed: %zu pictures in %.0f s", refresh, r.shown.size(), seconds);
        check(static_cast<double>(r.shown.size()) > refresh * seconds * 0.97, what);
    }
}

// A tearing swap chain at 120 Hz, a multiple of 60: the slot clock locks to each reference with lead 1/2, so each game
// frame shows one picture at t = 1/2 and then itself at t = 1, on its own slot, and no sequence is replaced.
void test_locked_rate() {
    SimDisplay display = display_at(120.0, false);
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
    const Run r = run(schedule, 300, kFrequency, {kFrequency / 500});
    std::size_t generated = 0, frames = 0, wrong = 0;
    for (std::size_t i = r.shown.size() / 2; i < r.shown.size(); ++i) {
        const SchedulePicture& p = r.shown[i].picture;
        if (p.kind == SchedulePicture::Kind::Generated) {
            ++generated;
            wrong += std::abs(p.t - 0.5) > 1e-3 ? 1u : 0u;
        } else {
            ++frames;
            wrong += std::abs(p.t - 1.0) > 1e-3 ? 1u : 0u;
        }
    }
    check(wrong == 0u, "locked 120 Hz: pictures at t = 1/2 and t = 1 exactly");
    check(generated + 1u >= frames && frames + 1u >= generated, "locked 120 Hz: one generated picture per frame");
    check(r.superseded == 0u, "locked 120 Hz: no sequence replaced");
}

// What each list of a run's settled part showed (G2.2): its frame shown on a slot at t = 1 (the real picture), how many
// pictures it took (walks), and its sequence's lead.
struct ListShows {
    std::size_t lists = 0;
    std::size_t real = 0;         // lists whose frame was shown at t = 1 on a slot
    std::size_t walks_wrong = 0;  // lists that took other than `walks` pictures
    std::size_t lead_wrong = 0;   // pictures whose sequence's lead is not `lead`
    std::size_t off_spacing = 0;  // a list's slots not `spacing` apart (0: not checked)
    bool on_grid = true;          // every slot a vblank of `grid`
};

ListShows list_shows(const Run& r, std::size_t from, std::size_t to, std::size_t walks, double lead,
                     std::int64_t spacing, const SimDisplay* grid) {
    ListShows l;
    for (std::size_t list = from; list < to; ++list) {
        ++l.lists;
        std::size_t pictures = 0;
        bool real = false;
        std::int64_t last_slot = 0;
        for (const Shown& s : r.shown) {
            if (s.frame != static_cast<int>(list)) continue;
            ++pictures;
            if (std::abs(s.lead - lead) > 1e-9) ++l.lead_wrong;  // `walks` 0: the walks are not judged
            if (grid != nullptr && (s.picture.slot - grid->vblank0) % grid->period != 0) l.on_grid = false;
            if (spacing != 0 && last_slot != 0 && s.picture.slot - last_slot != spacing) ++l.off_spacing;
            last_slot = s.picture.slot;
            real |= s.picture.kind == SchedulePicture::Kind::Frame && !s.picture.flush &&
                    (std::abs(s.picture.t - 1.0) < 1e-3 ||
                     (s.nearest && std::abs(s.slot_t() - 1.0) <= s.lead + 1e-6));
        }
        l.real += real ? 1u : 0u;
        l.walks_wrong += walks != 0u && pictures != walks ? 1u : 0u;
    }
    return l;
}

// The lead a sequence of a clock not locked has (PW3): half a slot's share of a step, at most half a step. `slot`: the
// slot's length in ticks.
double fractional_lead(std::int64_t slot) {
    return 0.5 * std::min(1.0, static_cast<double>(slot) * kGameStepRate / static_cast<double>(kFrequency));
}

// The slot length a display's sequences run at: its vblanks (every n-th, kept above 60) when timed, else one over the
// present rate (61 at the least), the pacer's own clock.
std::int64_t slot_length(const SimDisplay& display, double rate) {
    const double asked = std::max(kGameStepRate + 1.0, rate);
    if (display.timed && !display.variable) {
        const double refresh = static_cast<double>(kFrequency) / static_cast<double>(display.period);
        return static_cast<std::int64_t>(vblanks_per_slot(refresh, asked)) * display.period;
    }
    return std::max<std::int64_t>(1, static_cast<std::int64_t>(static_cast<double>(kFrequency) / asked));
}

// PW3: a tearing swap chain at 144 Hz, a free-running clock the step is not locked to. Each sequence has a fractional
// lead, half a slot's share of a step (30/144), and shows its frame on the slot nearest t = 1, half a slot from it at
// most, so every list's real frame is shown once and none is replaced before it (with lead 0 every one was: the frame
// never shown). The generated pictures' content time stays linear in present time, and each shows the game half a slot
// later than lead 0 did: the delay less half a slot before its slot (lead 0: the whole delay).
void test_free_running() {
    SimDisplay display = display_at(144.0, false);
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
    const Run r = run(schedule, 600, kFrequency, {kFrequency / 500});
    const Evenness e = evenness(r, r.shown.size() / 2, kFrequency / 145, nullptr);
    check(e.rising, "free-running 144 Hz: slots a slot apart");
    char what[200];
    std::snprintf(what, sizeof what, "free-running 144 Hz: the generated pictures' content time linear (spread %.0f ticks)",
                  e.spread);
    check(e.spread <= kFrequency / 5000.0, what);
    const std::int64_t slot = slot_length(display, 144.0);
    bool leads = !r.shown.empty();
    for (const Shown& s : r.shown) leads &= s.nearest && std::abs(s.lead - fractional_lead(slot)) < 1e-12;
    check(leads, "free-running 144 Hz: every sequence's lead half a slot's share of a step (30/144)");
    const ListShows l = list_shows(r, 300, 590, 0, fractional_lead(slot), 0, nullptr);
    std::snprintf(what, sizeof what,
                  "free-running 144 Hz: real frames %zu of %zu lists, on the slot nearest t = 1 (at most %.3f slot from "
                  "it, %zu further), none early (%zu)",
                  l.real, l.lists, e.edge_most, e.edge_wrong, e.early);
    check(l.real == l.lists && e.edge_wrong == 0u && e.early == 0u && e.edge_frames > 0u, what);
    std::snprintf(what, sizeof what, "free-running 144 Hz: no sequence replaced before its frame (%llu)",
                  static_cast<unsigned long long>(r.superseded));
    check(r.superseded == 0u, what);
    // A generated picture shows the game the delay less half a slot before its slot.
    const double delay = static_cast<double>(schedule.delay_qpc());
    double worst = 0.0;
    for (std::size_t i = r.shown.size() / 2; i < r.shown.size(); ++i) {
        const Shown& s = r.shown[i];
        if (s.picture.kind != SchedulePicture::Kind::Generated) continue;
        const double lag = static_cast<double>(s.picture.slot) - s.content();
        worst = std::max(worst, std::abs(lag - (delay - static_cast<double>(slot) / 2.0)));
    }
    std::snprintf(what, sizeof what,
                  "free-running 144 Hz: each generated picture shows the game the delay less half a slot before its slot "
                  "(worst %.0f ticks off)",
                  worst);
    check(worst <= kFrequency / 10'000.0 + 1.0, what);
}

// I-004: a sequence starts at its list's arrival, its reference its own step's moment plus the delay, so a picture
// shows the game the delay after the moment it shows (today's 2 ms lateness: about 2.2 ms), where the present the
// next step asks for put it a whole step and more later. At 144 Hz: on vblanks the step locks to (120 Hz) the reference
// moves on to the next vblank (G2.2, test_lead_at_multiples).
void test_starts_at_arrival() {
    SimDisplay display = display_at(144.0, true);
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
    const Run r = run(schedule, 600, kFrequency, {kFrequency / 500});
    double worst = 0.0;
    for (std::size_t i = r.references.size() / 2; i < r.references.size() && i < r.steps.size(); ++i) {
        worst = std::max(worst, static_cast<double>(r.references[i] - r.steps[i]));
    }
    // The delay's estimate moves up and down by its 0.1 ms step around the lateness's top, so a reference is within one
    // step of the delay last set.
    const double delay = static_cast<double>(schedule.delay_qpc()) + kFrequency / 10000.0;
    char what[160];
    std::snprintf(what, sizeof what, "each reference its own step's moment plus the delay (worst %.0f ticks, delay %.0f)",
                  worst, delay);
    check(worst <= delay && delay < kStep / 4.0, what);
    const Evenness e = evenness(r, r.shown.size() / 2, display.period, &display);
    std::snprintf(what, sizeof what, "a picture shows the game at most the delay before its slot (%.0f ticks)", e.lag_max);
    check(e.lag_max <= delay, what);
}

// The game's lateness varies: the step clock's delay follows its 97th percentile, so the content keeps its speed; a slot
// between a list's arrival and its reference shows the sequence before at its own t (N-1084: none early).
void test_varying_lateness() {
    SimDisplay display;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(1u, 0);
    std::vector<std::int64_t> late;
    for (int i = 0; i < 100; ++i) late.push_back(kFrequency / 1000 + (i * 37 % 100) * (kFrequency / 100'000));  // 1-2 ms
    const Run r = run(schedule, 1200, kFrequency, late);
    const Evenness e = evenness(r, r.shown.size() / 2, display.period, &display);
    char what[120];
    std::snprintf(what, sizeof what, "1-2 ms lateness at 120 Hz: content time linear (spread %.0f ticks)", e.spread);
    check(e.spread <= kFrequency / 2000.0, what);
    std::snprintf(what, sizeof what, "1-2 ms lateness at 120 Hz: few frames held (%zu of %zu pictures)", e.held,
                  r.shown.size() / 2);
    check(e.held * 20u <= r.shown.size() / 2, what);
    std::snprintf(what, sizeof what, "1-2 ms lateness at 120 Hz: no picture shown early (%zu)", e.early);
    check(e.early == 0u, what);
    const double delay_ms = static_cast<double>(schedule.delay_qpc()) * 1000.0 / kFrequency;
    std::snprintf(what, sizeof what, "the delay covers the lateness's top, plus its guard (%.2f ms)", delay_ms);
    check(delay_ms > 1.8 && delay_ms < 2.4, what);
}

// P-377: the lists that a run walks twice at one t, or at a t below one it walked (each picture's t; a frame's is 1), or
// whose frame it shows more than once. A walk at a t already walked starts a new history (walk_time), so it does not draw
// what the first walk drew; RenderCore walks a superseded sequence once more, at t = 1, which only a sequence that has not
// shown its frame can be (supersede), so pictures of strictly rising t keep that walk single too.
std::size_t lists_walked_twice_at_one_t(const Run& r) {
    std::size_t lists = 0;
    int list = -1;
    double last = -1.0;
    bool twice = false;
    for (const Shown& s : r.shown) {
        const double t = s.picture.kind == SchedulePicture::Kind::Frame ? 1.0 : s.picture.t;
        if (s.frame != list) {
            lists += twice ? 1u : 0u;
            list = s.frame;
            last = -1.0;
            twice = false;
        }
        twice |= t <= last;
        last = t;
    }
    return lists + (twice ? 1u : 0u);
}

// Every rate of file E A.5 and the head's "Any refresh rate" sample points (G2.1 proof 1): the named rates, 300 random
// ones between 40 and 500 Hz from a fixed seed (most not whole numbers), each on timed vblanks and on a swap chain that
// tears, under steady, varying and spiking load. No picture is early, none is two in a vblank, each slot of a timed
// display is a vblank, no list's frame is shown twice; under steady and varying load each picture shows the game at
// most the delay (under half a step) before its slot. G2.2 proof 1: a sequence is locked, lead 1/k, at a whole multiple
// of 60: on timed vblanks where the step locks to them (exact, as galaxy/step_lock.h with in-between pictures on), on a
// swap chain that tears within 0.2 %. PW3: at every other rate its lead is half a slot's share of a step (fractional_lead)
// and its frame shows on the slot nearest t = 1, never more than half a slot from it.
double expected_lead(double refresh, bool timed, const SimDisplay& display) {
    const double k = std::round(refresh / kGameStepRate);
    const double off = std::abs(refresh - k * kGameStepRate);
    if (k >= 2.0 && off * (timed ? 5000.0 : 500.0) <= k * kGameStepRate) return 1.0 / k;
    return fractional_lead(slot_length(display, refresh));
}

// The head's sample rates: the named ones and 300 random ones between 40 and 500 Hz from a fixed seed.
std::vector<double> sample_rates() {
    std::vector<double> rates{40.0, 48.0, 50.0, 59.94, 60.0, 72.0, 75.0, 82.37, 90.0, 100.0, 119.88, 120.0,
                              144.0, 165.0, 180.0, 200.0, 240.0, 360.0, 480.0, 500.0};
    std::mt19937 random(20261124u);
    std::uniform_real_distribution<double> any(40.0, 500.0);
    for (int i = 0; i < 300; ++i) rates.push_back(any(random));
    return rates;
}

void test_every_rate() {
    const std::vector<double> rates = sample_rates();
    std::vector<std::int64_t> steady{kFrequency / 500};
    std::vector<std::int64_t> varying;
    for (int i = 0; i < 64; ++i) varying.push_back(kFrequency / 1000 + (i * 29 % 64) * (kFrequency / 12'800));  // 1-6 ms
    std::vector<std::int64_t> spiking(60, kFrequency / 500);
    spiking[30] = kFrequency / 40;  // 25 ms: a list later than its step
    const std::vector<std::int64_t>* loads[] = {&steady, &varying, &spiking};
    const char* load_names[] = {"steady", "varying", "spiking"};
    unsigned bad = 0;
    for (const double refresh : rates) {
        for (const bool timed : {true, false}) {
            for (int l = 0; l < 3; ++l) {
                SimDisplay display = display_at(refresh, timed);
                FrameSchedule schedule(display, kFrequency);
                const unsigned generated = interpolated_frames_per_game_frame(refresh);
                schedule.configure(generated, 0);
                const Run r = run(schedule, 240, kFrequency, *loads[l]);
                const Evenness e = evenness(r, r.shown.size() / 4, timed ? display.period : 1, timed ? &display : nullptr);
                const bool interpolated = generated != 0u;
                const double lead = interpolated ? expected_lead(refresh, timed, display) : 0.0;
                bool leads = true;
                for (const Shown& s : r.shown) leads &= std::abs(s.lead - lead) < 1e-9;
                const std::size_t twice = lists_walked_twice_at_one_t(r);
                // Under steady load every list's real frame is shown (PW3: on a clock not locked too).
                const ListShows shows = list_shows(r, 120, 230, 0, lead, 0, nullptr);
                const bool real = !interpolated || l != 0 || shows.real == shows.lists;
                const bool ok = e.early == 0u && e.frames_once && (!interpolated || (e.rising && e.on_grid)) &&
                                (!interpolated || l == 2 || e.lag_max < kStep / 2.0) && leads && twice == 0u &&
                                e.edge_wrong == 0u && real;
                if (!ok && bad++ < 10u) {
                    std::printf("  %.2f Hz %s %s: early %zu, frames once %d, rising %d, on grid %d, lag %.0f ticks, "
                                "lead %s, lists walked twice at one t %zu, edge frames past half a slot %zu, real frames "
                                "%zu of %zu\n",
                                refresh, timed ? "timed" : "tearing", load_names[l], e.early, e.frames_once ? 1 : 0,
                                e.rising ? 1 : 0, e.on_grid ? 1 : 0, e.lag_max, leads ? "right" : "WRONG", twice,
                                e.edge_wrong, shows.real, shows.lists);
                }
            }
        }
    }
    char what[120];
    std::snprintf(what, sizeof what, "every rate, timed and tearing, three loads: %u of %zu runs wrong", bad,
                  rates.size() * 6u);
    check(bad == 0u, what);
}

// G2.2 proofs 1 and 2 (I-002): at 120, 180, 240, 360 and 480 Hz on timed vblanks, the step locked to them and started
// its work's budget (its longest work and 1.5 ms) before a vblank, as the host's frame phase does: each sequence has
// lead 1/k, its last slot is a vblank that shows its frame at t = 1, and each step takes k walks, none unseen (before:
// lead 0, 5 to 13 real pictures in 2,640 steps, k + 1 walks a step). Steady and varying lateness.
void test_lead_at_multiples() {
    std::vector<std::int64_t> steady{kFrequency / 500};
    std::vector<std::int64_t> varying;
    for (int i = 0; i < 64; ++i) varying.push_back(kFrequency / 1000 + (i * 29 % 64) * (kFrequency / 12'800));  // 1-6 ms
    for (const double refresh : {120.0, 180.0, 240.0, 360.0, 480.0}) {
        for (const std::vector<std::int64_t>* late : {&steady, &varying}) {
            SimDisplay display = display_at(refresh, true);
            FrameSchedule schedule(display, kFrequency);
            const unsigned generated = interpolated_frames_per_game_frame(refresh);
            schedule.configure(generated, 0);
            const std::size_t k = generated + 1u;
            const std::int64_t budget = *std::max_element(late->begin(), late->end()) + kFrequency * 15 / 10'000;
            const std::int64_t first = display.vblank0 + 600 * display.period - budget;
            const Run r = run(schedule, 600, first, *late, kFrequency / 2000, true, nullptr,
                              static_cast<double>(static_cast<std::int64_t>(k) * display.period));
            const ListShows l = list_shows(r, 300, 590, k, 1.0 / static_cast<double>(k), 0, &display);
            char what[200];
            std::snprintf(what, sizeof what,
                          "%.0f Hz locked, %s lateness: real pictures %zu of %zu lists, walks other than %zu: %zu, "
                          "lead not 1/%zu: %zu, on vblanks %d",
                          refresh, late == &steady ? "steady" : "1-6 ms", l.real, l.lists, k, l.walks_wrong, k,
                          l.lead_wrong, l.on_grid ? 1 : 0);
            check(l.real == l.lists && l.walks_wrong == 0u && l.lead_wrong == 0u && l.on_grid, what);
            // Each reference moved to the first vblank at or after its step's moment plus the delay (within the delay
            // estimate's 0.1 ms step).
            const std::int64_t delay = schedule.delay_qpc();
            std::size_t moved_wrong = 0;
            for (std::size_t i = 300; i < 590 && i < r.references.size(); ++i) {
                const std::int64_t after = r.references[i] - (r.steps[i] + delay);
                moved_wrong += (r.references[i] - display.vblank0) % display.period != 0 ||
                                       after < -kFrequency / 10'000 || after >= display.period + kFrequency / 10'000
                                   ? 1u
                                   : 0u;
            }
            std::snprintf(what, sizeof what, "%.0f Hz locked, %s lateness: references not on the next vblank: %zu",
                          refresh, late == &steady ? "steady" : "1-6 ms", moved_wrong);
            check(moved_wrong == 0u, what);
        }
    }
    // R-008: a present rate under the display's, a whole multiple of 60 whose slots are every n-th vblank (120 a
    // second on 240 Hz: every second vblank, the step four): locked too, each sequence lead 1/k, its frame shown at
    // t = 1, the slots n vblanks apart (before: lead 0, the frame walked unseen, the delay measured on the few frames
    // that came out on a slot).
    for (const std::array<double, 2> pair : {std::array<double, 2>{240.0, 120.0}, std::array<double, 2>{360.0, 120.0},
                                             std::array<double, 2>{480.0, 240.0}, std::array<double, 2>{480.0, 120.0}}) {
        for (const std::vector<std::int64_t>* late : {&steady, &varying}) {
            SimDisplay display = display_at(pair[0], true);
            display.rate = pair[1];
            FrameSchedule schedule(display, kFrequency);
            const unsigned generated = interpolated_frames_per_game_frame(pair[1]);
            schedule.configure(generated, 0);
            const std::size_t k = generated + 1u;
            const std::int64_t n = std::llround(pair[0] / pair[1]);
            const std::int64_t budget = *std::max_element(late->begin(), late->end()) + kFrequency * 15 / 10'000;
            const std::int64_t first = display.vblank0 + 600 * display.period - budget;
            const Run r = run(schedule, 600, first, *late, kFrequency / 2000, true, nullptr,
                              static_cast<double>(static_cast<std::int64_t>(k) * n * display.period));
            const ListShows l = list_shows(r, 300, 590, k, 1.0 / static_cast<double>(k), n * display.period, &display);
            char what[220];
            std::snprintf(what, sizeof what,
                          "%.0f Hz at %.0f a second, %s lateness: real pictures %zu of %zu lists, walks other than %zu: "
                          "%zu, lead not 1/%zu: %zu, slots not %lld vblanks apart: %zu, on vblanks %d",
                          pair[0], pair[1], late == &steady ? "steady" : "1-6 ms", l.real, l.lists, k, l.walks_wrong, k,
                          l.lead_wrong, static_cast<long long>(n), l.off_spacing, l.on_grid ? 1 : 0);
            check(l.real == l.lists && l.walks_wrong == 0u && l.lead_wrong == 0u && l.off_spacing == 0u && l.on_grid,
                  what);
        }
    }
    // PW3: the step not locked (59.94 Hz's multiple, 119.88 Hz, is 0.1 % off: in-between pictures keep the step at
    // exactly 60). Each sequence's lead is half a vblank's share of a step (the measured refresh period: 1/3.996), and its
    // frame shows on the vblank nearest t = 1: every list's real frame, none replaced before it (lead 0: none shown).
    SimDisplay display = display_at(119.88, true);
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(119.88), 0);
    const Run r = run(schedule, 300, kFrequency, steady);
    const double lead = fractional_lead(display.period);
    bool fractional = !r.shown.empty();
    for (const Shown& s : r.shown) fractional &= s.nearest && std::abs(s.lead - lead) < 1e-12;
    check(fractional, "119.88 Hz timed: the step is not locked, each lead half a vblank's share of a step");
    const ListShows l = list_shows(r, 150, 290, 0, lead, 0, &display);
    const Evenness e = evenness(r, r.shown.size() / 2, display.period, &display);
    char what[200];
    std::snprintf(what, sizeof what,
                  "119.88 Hz timed: real frames %zu of %zu lists on vblanks %d, at most %.3f vblank from t = 1 (%zu "
                  "further), none early (%zu), none replaced (%llu)",
                  l.real, l.lists, l.on_grid ? 1 : 0, e.edge_most, e.edge_wrong, e.early,
                  static_cast<unsigned long long>(r.superseded));
    check(l.real == l.lists && l.on_grid && e.edge_wrong == 0u && e.early == 0u && r.superseded == 0u, what);
}

// G2.2 proof 5: a variable refresh display, whose slot clock is the pacer's own (its vblanks, here timed at 144 Hz, are
// never the clock). At a limit of 60, 120 or 180 under a cap of 224, and 240 under a cap of 240, each sequence has
// lead 1/k and its last slot shows its frame at t = 1, the slots 1/limit apart from the reference; at 60 every picture
// is a real one. At 90, 100, 144 and 82.37, and at 240 above a cap of 224 (the cap's 224 then), the step is not locked
// (PW3): the lead is half a slot's share of a step, and every list's frame shows on the slot nearest t = 1.
void test_variable_clock() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    struct Case {
        double limit;
        double cap;
        std::size_t k;  // 0: no lead
    };
    const Case cases[] = {{60.0, 224.0, 1}, {120.0, 224.0, 2}, {180.0, 224.0, 3}, {240.0, 240.0, 4},
                          {90.0, 224.0, 0}, {100.0, 224.0, 0}, {144.0, 224.0, 0}, {82.37, 224.0, 0},
                          {240.0, 224.0, 0}};
    for (const Case& c : cases) {
        SimDisplay display = display_at(144.0, true);
        display.variable = true;
        display.cap = c.cap;
        display.rate = c.limit;
        FrameSchedule schedule(display, kFrequency);
        const double rate = std::min(c.limit, c.cap);
        schedule.configure(interpolated_frames_per_game_frame(rate), 0);
        const Run r = run(schedule, 300, kFrequency, steady);
        char what[200];
        if (c.k == 1u) {
            bool real = !r.shown.empty();
            for (const Shown& s : r.shown) real &= s.picture.kind == SchedulePicture::Kind::Frame;
            std::snprintf(what, sizeof what, "variable refresh, limit 60: every picture a real one");
            check(real, what);
            continue;
        }
        if (c.k == 0u) {
            const double lead = fractional_lead(slot_length(display, rate));
            bool fractional = !r.shown.empty();
            for (const Shown& s : r.shown) fractional &= s.nearest && std::abs(s.lead - lead) < 1e-12;
            const ListShows l = list_shows(r, 150, 290, 0, lead, 0, nullptr);
            const Evenness e = evenness(r, r.shown.size() / 2, 1, nullptr);
            std::snprintf(what, sizeof what,
                          "variable refresh, limit %.2f under a cap of %.0f: lead %.4f in every sequence %d, real frames "
                          "%zu of %zu lists, %zu more than half a slot from t = 1, early %zu",
                          c.limit, c.cap, lead, fractional ? 1 : 0, l.real, l.lists, e.edge_wrong, e.early);
            check(fractional && l.real == l.lists && e.edge_wrong == 0u && e.early == 0u, what);
            continue;
        }
        const auto spacing = static_cast<std::int64_t>(static_cast<double>(kFrequency) / c.limit);
        const ListShows l = list_shows(r, 150, 290, c.k, 1.0 / static_cast<double>(c.k), spacing, nullptr);
        std::snprintf(what, sizeof what,
                      "variable refresh, limit %.0f under a cap of %.0f: real pictures %zu of %zu lists, walks other "
                      "than %zu: %zu, lead wrong %zu, slots not 1/limit apart %zu",
                      c.limit, c.cap, l.real, l.lists, c.k, l.walks_wrong, l.lead_wrong, l.off_spacing);
        check(l.real == l.lists && l.walks_wrong == 0u && l.lead_wrong == 0u && l.off_spacing == 0u, what);
    }
}

// A variable refresh: no timed vblanks, the rate each list sees moving through the display's range (48 to 144 Hz and
// back). No picture is early, the slots rise, each picture shows the game at most the delay before its slot.
void test_variable_refresh() {
    std::vector<double> range;
    for (int i = 0; i < 64; ++i) {
        range.push_back(96.0 + 48.0 * std::sin(static_cast<double>(i) * 0.098));  // 48 to 144 Hz
    }
    SimDisplay display = display_at(144.0, false);
    display.vsync_on = true;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
    const Run r = run(schedule, 600, kFrequency, {kFrequency / 500}, kFrequency / 2000, true, nullptr, kStep, &display,
                      &range);
    const Evenness e = evenness(r, r.shown.size() / 4, 1, nullptr);
    char what[160];
    std::snprintf(what, sizeof what, "variable refresh 48-144 Hz: early %zu, rising %d, lag %.0f ticks", e.early,
                  e.rising ? 1 : 0, e.lag_max);
    check(e.early == 0u && e.rising && e.frames_once && e.lag_max < kStep / 2.0, what);
}

// G2.3.1 proof 1: the display model, Direct3D's (SimSwapChain: frame latency 1, the frame statistics read after each
// present). At every sample rate of the head that has in-between pictures, with the compositor holding pictures 0 and
// 1 refreshes, steady lateness: once the lead has settled, each picture is shown at the refresh it was drawn for (its
// slot, whose t it shows), every slot a vblank, one picture a refresh, none early, no frame twice. The lead is the least
// the display allows (held + 1 refreshes) at every rate, and the same for every picture once settled: the queue paces
// the presents, and a picture ready in time reaches its refresh with the queue empty before it (R-009; R-008 started a
// refresh above it, from a lead that went up and down). The same at 240 Hz with the refresh period read a tick short
// every second time, as DWM reads it (R-009: rounded up, that raised the lead a refresh with nothing late). A
// compositor that starts holding a refresh more raises the lead from what was shown, and the pictures reach their slots
// again. A variable refresh (the pacer's clock) and a display with no answers keep lead 0: today's slots.
void test_display_model() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    const std::int64_t walk = kFrequency / 2000;
    const auto on_slots = [](const Run& r, std::size_t from) {
        std::size_t off = 0;
        for (std::size_t i = from; i < r.shown.size(); ++i) {
            off += !r.shown[i].picture.flush && r.displayed[i] != r.shown[i].picture.slot ? 1u : 0u;
        }
        return off;
    };
    unsigned bad = 0;
    std::size_t runs = 0;
    for (const double refresh : sample_rates()) {
        const unsigned generated = interpolated_frames_per_game_frame(refresh);
        if (generated == 0u) continue;  // no slots: each picture a game frame, shown at once
        for (const std::int64_t held : {std::int64_t{0}, std::int64_t{1}}) {
            ++runs;
            SimDisplay display = display_at(refresh, true);
            SimSwapChain chain{display};
            chain.held = held;
            display.model = &chain.model;
            display.queue = 1u;
            FrameSchedule schedule(display, kFrequency);
            schedule.configure(generated, 0);
            // 20 s: a game that does not tell its moments sizes the lead from the needs of the last 8 s (G10.5), so a
            // first second's need above the least leaves it 9 s on; the last third is settled.
            const Run r = run(schedule, 1200, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
            const std::size_t from = r.shown.size() * 2 / 3;
            const std::size_t off = on_slots(r, from);
            const Evenness e = evenness(r, from, display.period, &display);
            const std::int64_t lead = schedule.display_lead();
            const std::int64_t least = (held + 1) * display.period;
            const bool lead_ok =
                lead == least && std::all_of(r.leads.begin() + static_cast<std::ptrdiff_t>(from), r.leads.end(),
                                             [&](std::int64_t l) { return l == least; });
            const bool ok = off == 0u && e.early == 0u && e.frames_once && e.rising && e.on_grid && lead_ok;
            if (!ok && bad++ < 10u) {
                std::printf("  %.2f Hz held %lld: off their slots %zu of %zu, early %zu, frames once %d, rising %d, "
                            "on grid %d, lead %lld ticks (least %lld)\n",
                            refresh, static_cast<long long>(held), off, r.shown.size() - from, e.early,
                            e.frames_once ? 1 : 0, e.rising ? 1 : 0, e.on_grid ? 1 : 0, static_cast<long long>(lead),
                            static_cast<long long>(least));
            }
        }
    }
    char what[160];
    std::snprintf(what, sizeof what, "the display model at every sample rate, held 0 and 1: %u of %zu runs wrong", bad, runs);
    check(runs > 500u && bad == 0u, what);

    // 240 Hz for 30 s, the refresh period read a tick short every second time: the lead stays the least for every
    // picture (a tick off at most, the period it is counted in), and every picture reaches its slot.
    {
        SimDisplay display = display_at(240.0, true);
        display.period_read_short = true;
        SimSwapChain chain{display};
        display.model = &chain.model;
        display.queue = 1u;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(240.0), 0);
        const Run r = run(schedule, 1800, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
        const std::size_t from = r.shown.size() / 6;
        std::size_t stepped = 0;
        std::size_t off = 0;  // a slot is a vblank as read, a tick or two from the one that shows it
        for (std::size_t i = from; i < r.leads.size(); ++i) {
            stepped += std::llabs(r.leads[i] - display.period) > 1 ? 1u : 0u;
            off += !r.shown[i].picture.flush && std::llabs(r.displayed[i] - r.shown[i].picture.slot) > display.period / 8
                       ? 1u
                       : 0u;
        }
        std::snprintf(what, sizeof what,
                      "240 Hz, the period read a tick short: %zu of %zu pictures with a lead off the least, %zu off "
                      "their slots",
                      stepped, r.leads.size() - from, off);
        check(r.leads.size() > 6000u && stepped == 0u && off == 0u, what);
    }

    // 240 Hz: the compositor starts holding a refresh more after 15 s.
    {
        SimDisplay display = display_at(240.0, true);
        SimSwapChain chain{display};
        display.model = &chain.model;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(240.0), 0);
        (void)run(schedule, 900, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
        const std::int64_t before = schedule.display_lead();
        chain.held = 1;
        const Run r = run(schedule, 900, kFrequency + static_cast<std::int64_t>(std::llround(900 * kStep)), steady, walk,
                          true, nullptr, kStep, &display, nullptr, &chain);
        const std::size_t off = on_slots(r, r.shown.size() * 2 / 3);
        std::snprintf(what, sizeof what,
                      "240 Hz, the compositor holding a refresh more: lead %lld then %lld ticks, %zu pictures off their "
                      "slots",
                      static_cast<long long>(before), static_cast<long long>(schedule.display_lead()), off);
        check(before == display.period && schedule.display_lead() == 2 * display.period && off == 0u, what);
    }
    // No refresh to ask for under a variable refresh, no answers from a display without a model: lead 0.
    {
        SimDisplay display = display_at(144.0, true);
        display.variable = true;
        display.cap = 144.0;
        SimSwapChain chain{display};
        display.model = &chain.model;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
        (void)run(schedule, 300, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
        check(schedule.display_lead() == 0 && schedule.display_delay_qpc() == 0,
              "a variable refresh: the pacer's clock, no display lead");
    }
    {
        SimDisplay display = display_at(144.0, true);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
        (void)run(schedule, 300, kFrequency, steady);
        check(schedule.display_lead() == 0 && schedule.display_delay_qpc() == 0,
              "a display with no answers: no display lead, today's slots");
    }
}

// R-009's runaway: at the boot's load every present Vulkan reported for a second was shown 15 refreshes after its call,
// that second's least became the display's hold, and the lead went to 15 and 16 refreshes and stayed 25 s. The model
// leaves a stall's presents out (DisplayModel kStallHeld); the lead is never above the queue's depth and two refreshes;
// in play it steps up once at most; under a wipe it rises a refresh a second at most (brief AD).
void test_lead_bounds() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    const std::int64_t walk = kFrequency / 2000;
    char what[200];
    // The model: a second of presents on time, then two of presents each shown 15 refreshes after its call and late for
    // its slot, then one on time: the hold stays 0.
    {
        DisplayModel model(kFrequency);
        const std::int64_t p = kFrequency / 240;
        std::uint64_t id = 0;
        std::int64_t call = p / 2;
        for (int i = 0; i < 240 * 3 + 1; ++i, call += p) {
            const bool stalled = i >= 240 && i < 720;
            const std::int64_t first = (call / p + 1) * p;
            model.presented(++id, first, call, call);
            model.displayed(id, first + (stalled ? 15 * p : 0), p);
        }
        std::snprintf(what, sizeof what, "a stall's presents held 15 refreshes: the display's hold read %lld (0 wanted)",
                      static_cast<long long>(model.held()));
        check(model.held() == 0, what);
    }
    // The bound: pictures late every second for 20 s, nothing told (late windows raise the lead at once): with a queue 1
    // deep at most 3 refreshes, with none (the display's most hold, 2, for it) at most 4.
    for (const unsigned queue : {1u, 0u}) {
        SimDisplay display = display_at(240.0, true);
        display.queue = queue;
        SimSwapChain chain{display};
        chain.work_most = 3 * display.period;
        display.model = &chain.model;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(240.0), 0);
        const Run r = run(schedule, 1200, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
        const std::int64_t top = (queue != 0u ? queue : 2u) + 2u;
        std::snprintf(what, sizeof what, "the lead's bound, queue %u, pictures late: at most %.2f refreshes (%lld allowed)",
                      queue, static_cast<double>(r.lead_most) / static_cast<double>(display.period),
                      static_cast<long long>(top));
        check(r.lead_most > 0 && r.lead_most <= top * display.period, what);
    }
    // In play, the compositor holding a refresh more: the lead takes one step up at most, once (brief AD, G10.5: the
    // step up to stop repeated misses); under a wipe it rises one refresh, no faster than a refresh a second, and stays
    // at most the queue's depth and two.
    {
        SimDisplay display = display_at(240.0, true);
        display.queue = 1u;
        SimSwapChain chain{display};
        display.model = &chain.model;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(240.0), 0);
        g_screen_covered.store(0, std::memory_order_relaxed);
        std::int64_t first = kFrequency;
        const auto phase = [&](int frames) {
            const Run r = run(schedule, frames, first, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
            first += static_cast<std::int64_t>(std::llround(frames * kStep));
            return r;
        };
        (void)phase(600);
        const std::int64_t before = schedule.display_lead();
        chain.held = 1;
        const Run play = phase(600);
        std::size_t changes = 0;
        for (std::size_t i = 1; i < play.leads.size(); ++i) changes += play.leads[i] != play.leads[i - 1] ? 1u : 0u;
        const bool still = changes <= 1u && std::all_of(play.leads.begin(), play.leads.end(), [&](std::int64_t l) {
                               return l == before || l == before + display.period;
                           });
        g_screen_covered.store(1, std::memory_order_relaxed);
        const Run half = phase(30);  // half a second under the wipe
        const Run wipe = phase(240);
        g_screen_covered.store(-1, std::memory_order_relaxed);
        std::snprintf(what, sizeof what,
                      "in play the lead steps up once at most (%lld ticks, every picture %d), under the wipe it rises a refresh "
                      "(half a second %.2f, after 4 s %.2f refreshes; at most 3)",
                      static_cast<long long>(before), still ? 1 : 0,
                      static_cast<double>(half.lead_most) / static_cast<double>(display.period),
                      static_cast<double>(schedule.display_lead()) / static_cast<double>(display.period));
        check(before == display.period && still && half.lead_most <= 2 * display.period &&
                  schedule.display_lead() == 2 * display.period && wipe.lead_most <= 3 * display.period,
              what);
    }
}

// The Vulkan and Android answers (G2.3.2): a swap chain that takes each present's time (present timing) holds a picture
// to the refresh it asks for, with no wait or hold of the renderer's. At every sample rate, the display holding 0 (the
// PC), 1 and 2 refreshes (Android's compositor), each picture is shown at its slot, which is the refresh its t was drawn
// for, and the lead comes down to the least the display allows.
void test_display_model_asked() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    const std::int64_t walk = kFrequency / 2000;
    const auto off_slots = [](const Run& r, std::size_t from) {
        std::size_t off = 0;
        for (std::size_t i = from; i < r.shown.size(); ++i) {
            off += !r.shown[i].picture.flush && r.displayed[i] != r.shown[i].picture.slot ? 1u : 0u;
        }
        return off;
    };
    unsigned bad = 0;
    std::size_t runs = 0;
    for (const double refresh : sample_rates()) {
        const unsigned generated = interpolated_frames_per_game_frame(refresh);
        if (generated == 0u) continue;  // no slots: each picture a game frame, shown at once
        for (const std::int64_t held : {std::int64_t{0}, std::int64_t{1}, std::int64_t{2}}) {
            ++runs;
            SimDisplay display = display_at(refresh, true);
            SimSwapChain chain{display};
            chain.held = held;
            chain.asks = true;
            display.model = &chain.model;
            FrameSchedule schedule(display, kFrequency);
            schedule.configure(generated, 0);
            const Run r = run(schedule, 900, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
            const std::size_t from = r.shown.size() * 2 / 3;
            const std::size_t off = off_slots(r, from);
            const Evenness e = evenness(r, from, display.period, &display);
            const std::int64_t lead = schedule.display_lead();
            const std::int64_t least = (held + 1) * display.period;
            // The lead is what the pictures needed (G10.5: the lead each was drawn with less its margin, apart from the
            // lead asked), and here every picture reaches its slot at the least: the least at every rate.
            const bool lead_ok = lead == least;
            const bool ok = off == 0u && e.early == 0u && e.frames_once && e.rising && e.on_grid && lead_ok &&
                            chain.model.held() == held;
            if (!ok && bad++ < 10u) {
                std::printf("  asked, %.2f Hz held %lld: off their slots %zu of %zu, early %zu, frames once %d, rising "
                            "%d, on grid %d, lead %lld ticks (least %lld), model held %lld\n",
                            refresh, static_cast<long long>(held), off, r.shown.size() - from, e.early,
                            e.frames_once ? 1 : 0, e.rising ? 1 : 0, e.on_grid ? 1 : 0, static_cast<long long>(lead),
                            static_cast<long long>(least), static_cast<long long>(chain.model.held()));
            }
        }
    }
    char what[180];
    std::snprintf(what, sizeof what,
                  "the asked times at every sample rate, held 0, 1 and 2: %u of %zu runs wrong", bad, runs);
    check(runs > 700u && bad == 0u, what);

    // 240 Hz: the display starts holding a refresh more after 15 s; the late pictures show it and the lead follows.
    {
        SimDisplay display = display_at(240.0, true);
        SimSwapChain chain{display};
        chain.asks = true;
        display.model = &chain.model;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(240.0), 0);
        (void)run(schedule, 900, kFrequency, steady, walk, true, nullptr, kStep, &display, nullptr, &chain);
        const std::int64_t before = schedule.display_lead();
        chain.held = 1;
        const Run r = run(schedule, 900, kFrequency + static_cast<std::int64_t>(std::llround(900 * kStep)), steady, walk,
                          true, nullptr, kStep, &display, nullptr, &chain);
        const std::size_t off = off_slots(r, r.shown.size() * 2 / 3);
        std::snprintf(what, sizeof what,
                      "240 Hz asked, the display holding a refresh more: lead %lld then %lld ticks, %zu pictures off "
                      "their slots",
                      static_cast<long long>(before), static_cast<long long>(schedule.display_lead()), off);
        check(before == display.period && schedule.display_lead() == 2 * display.period && off == 0u, what);
    }
}

// The model alone: a present's held refreshes, the least over a window of a second, the answers' end a second after
// the last report, a new swap chain starting it again.
void test_display_model_answers() {
    const std::int64_t period = kFrequency / 120;
    const std::int64_t v = 1'000'000;  // a refresh
    DisplayModel model(kFrequency);
    std::int64_t shown = 0;
    check(!model.display_time(v, shown), "the model gives no answer before a report");
    model.presented(1u, v + period, v + period / 4, v + period / 2);
    model.displayed(1u, v + 2 * period, period);  // shown a refresh past the first after its call
    check(model.held() == 1, "a present held a refresh past the first after its call: held 1");
    check(model.display_time(v + 3 * period + 1, shown) && shown == v + 5 * period,
          "a present after a refresh: the next refresh and one held");
    ShownPicture picture;
    check(model.take_shown(picture) && picture.slot == v + period && picture.shown == v + 2 * period &&
              picture.earliest == v + 2 * period && picture.margin == period - period / 4 - period,
          "the picture shown: its slot, the earliest refresh from its ready moment, its margin");
    check(!model.take_shown(picture), "each picture shown is taken once");
    // A present held 0 within the window: the least comes in at the window's end.
    model.presented(2u, 0, v + 2 * period + 10, v + 2 * period + 10);
    model.displayed(2u, v + 3 * period, period);
    check(model.held() == 1 && !model.take_shown(picture), "within the window the held stays; no slot, nothing taken");
    model.presented(3u, 0, v + kFrequency, v + kFrequency);
    model.displayed(3u, v + kFrequency + 2 * period, period);
    check(model.held() == 0, "at the window's end the least of its presents");
    check(!model.display_time(v + 2 * kFrequency + 3 * period, shown), "no answer a second after the last report");
    model.presented(1u, 0, v, v);
    check(!model.display_time(v, shown), "a new swap chain (its count from the start): no answer until a report");

    // Presents that asked their time (G2.3.2). One shown a refresh later than asked: the display's own hold, 1.
    const std::int64_t f = kFrequency;
    DisplayModel asked(f);
    asked.presented(1u, v + period, v, v + 10, true);
    asked.displayed(1u, v + 2 * period, period);
    check(asked.held() == 1, "an asked picture shown later than asked: the hold it shows is the display's");
    // Asked three refreshes past the model's and shown there: held by its own time, no sample. The window that ends
    // keeps the sample it had (1); the next ends with none and keeps the last.
    asked.presented(2u, v + f + 4 * period, v + f + 10, v + f + 10, true);
    asked.displayed(2u, v + f + 4 * period, period);
    asked.presented(3u, v + 2 * f + 4 * period, v + 2 * f + 10, v + 2 * f + 10, true);
    asked.displayed(3u, v + 2 * f + 4 * period, period);
    check(asked.held() == 1 && asked.display_time(v + 2 * f + 4 * period + 1, shown),
          "pictures held to a later asked refresh say nothing of the hold: a window with none keeps it, answers go on");
    check(asked.take_shown(picture) && picture.slot == v + 2 * f + 4 * period &&
              picture.shown == v + 2 * f + 4 * period,
          "an asked picture shown at its slot is reported as shown there");
    // Shown two refreshes later than asked: the display holds 2 now; at the window's end the least of the window.
    asked.presented(4u, v + 2 * f + 5 * period, v + 2 * f + 4 * period + 10, v + 2 * f + 4 * period + 10, true);
    asked.displayed(4u, v + 2 * f + 7 * period, period);
    check(asked.held() == 1, "within the window the held stays");
    asked.presented(5u, v + 3 * f + 5 * period, v + 3 * f + 4 * period + 10, v + 3 * f + 4 * period + 10, true);
    asked.displayed(5u, v + 3 * f + 7 * period, period);
    check(asked.held() == 2, "pictures shown later than asked show the display's hold, which the model takes");
}

// R-007: Direct3D's flip queue paces the pictures, with no hold before Present. A flip queue of frame latency 1
// (SimSwapChain) at 240, 144, 75 and 60 Hz, the compositor holding 0 and 1 refreshes; the render thread's work for a
// picture jitters from a tenth of a refresh to nine tenths, its wake is up to 0.5 ms late, and one picture in 50 is a
// hitch of 1.5 to 3 refreshes. After the first 2 s: no refresh goes without a new picture but those a hitch took (three
// at most for each), the lead never goes above its least and the queue's depth (held + 2 refreshes), and each picture
// whose own work was no hitch is shown at the refresh it was drawn for, whose t it shows. On G2.3.1's rule (the render
// thread held to the refresh before the slot) the same runs fail: the held thread starts the next picture late, the
// lead climbs to four game steps and a picture shows about every fifteen refreshes at 240 Hz.
void test_display_queue() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    unsigned bad = 0;
    for (const double refresh : {240.0, 144.0, 75.0, 60.0}) {
        for (const std::int64_t held : {std::int64_t{0}, std::int64_t{1}}) {
            SimDisplay display = display_at(refresh, true);
            display.queue = 1u;
            SimSwapChain chain{display};
            chain.held = held;
            chain.work_most = display.period * 9 / 10;
            chain.wake_most = kFrequency / 2000;
            chain.hitch_every = 50u;
            chain.hitch_from = display.period * 3 / 2;
            chain.hitch_to = display.period * 3;
            display.model = &chain.model;
            FrameSchedule schedule(display, kFrequency);
            schedule.configure(interpolated_frames_per_game_frame(refresh), 0);
            const Run r = run(schedule, 600, kFrequency, steady, display.period / 10, true, nullptr, kStep, &display,
                              nullptr, &chain);
            std::size_t from = 0;
            while (from < r.shown.size() && r.displayed[from] < r.displayed.front() + 2 * kFrequency) ++from;
            std::int64_t gaps = 0;
            std::int64_t after_hitch = 0;  // refreshes with no new picture right after a hitched one was shown
            std::size_t hitches = 0;
            std::size_t off = 0;
            for (std::size_t i = from; i < r.shown.size(); ++i) {
                hitches += r.hitched[i] ? 1u : 0u;
                if (i > from) gaps += (r.displayed[i] - r.displayed[i - 1]) / display.period - 1;
                if (i > from && r.hitched[i - 1] && !r.hitched[i]) {
                    after_hitch += (r.displayed[i] - r.displayed[i - 1]) / display.period - 1;
                }
                off += !r.shown[i].picture.flush && !r.hitched[i] && r.displayed[i] != r.shown[i].picture.slot ? 1u : 0u;
            }
            const std::int64_t refreshes = (r.displayed.back() - r.displayed[from]) / display.period;
            const std::int64_t lead_most = (held + 2) * display.period;
            const bool ok = refreshes > 0 && gaps <= 3 * static_cast<std::int64_t>(hitches) && off == 0u &&
                            r.lead_most <= lead_most && after_hitch == 0;
            std::printf("  flip queue %.0f Hz held %lld: %lld refreshes, %zu pictures, %lld without a new picture "
                        "(%lld right after a hitch), %zu hitches, %zu off their refresh, lead at most %.2f refreshes "
                        "(bound %lld), at the end %.2f\n",
                        refresh, static_cast<long long>(held), static_cast<long long>(refreshes),
                        r.shown.size() - from, static_cast<long long>(gaps), static_cast<long long>(after_hitch), hitches, off,
                        static_cast<double>(r.lead_most) / static_cast<double>(display.period),
                        static_cast<long long>(held + 2),
                        static_cast<double>(schedule.display_lead()) / static_cast<double>(display.period));
            bad += ok ? 0u : 1u;
        }
    }
    char what[120];
    std::snprintf(what, sizeof what, "Direct3D's flip queue paces the pictures, work jittering: %u of 8 runs wrong", bad);
    check(bad == 0u, what);
}

// No step moments: the arrival clock smooths the lists' times to the game's period.
void test_arrival_clock() {
    SimDisplay display;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(1u, 0);
    std::vector<std::int64_t> late;
    for (int i = 0; i < 64; ++i) late.push_back(kFrequency / 1000 + (i * 29 % 64) * (kFrequency / 64'000));  // 1-2 ms
    const Run r = run(schedule, 600, kFrequency, late, kFrequency / 2000, false);
    double worst = 0.0;
    for (std::size_t i = r.references.size() / 2; i + 1 < r.references.size(); ++i) {
        worst = std::max(worst, std::abs(static_cast<double>(r.references[i + 1] - r.references[i]) - kStep));
    }
    char what[120];
    std::snprintf(what, sizeof what, "arrivals a game step apart within 1/8 of the jitter (worst %.0f ticks)", worst);
    check(worst < kFrequency / 1000.0 / 8.0 + kStep / 60.0, what);
}

// An unlimited rate: no slot clock; each picture is due at once and shows the moment it is drawn for.
void test_unlimited() {
    SimDisplay display;
    display.timed = false;
    display.vsync_on = false;
    display.rate = std::numeric_limits<double>::infinity();
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(kUnboundedGeneratedFrames, 0);
    std::int64_t now = kFrequency;
    arrive(schedule, now, now, now - kFrequency / 500, true);
    check(schedule.unbounded() && schedule.slot_period() == 0, "unlimited: no slot clock");
    double t_before = -1.0;
    bool linear = true;
    unsigned pictures = 0;
    for (; pictures < 1000; ++pictures) {
        const SchedulePicture p = schedule.next(now, false);
        if (p.kind != SchedulePicture::Kind::Generated) break;
        linear = linear && p.slot == now && p.t >= t_before;
        t_before = p.t;
        schedule.generated_drawn(kFrequency / 1000, true);
        now += kFrequency / 1000;  // a picture a millisecond
    }
    check(linear, "unlimited: each picture at its own moment, t rising");
    check(pictures >= 15u && pictures <= 18u, "unlimited: a picture a millisecond until the frame's moment");
    check(schedule.next(now, false).kind == SchedulePicture::Kind::None, "unlimited: the frame shown once");
    // A list in before its reference with nothing playing: the next picture waits for the reference, not drawn early.
    arrive(schedule, now, now, now, true);
    const SchedulePicture early = schedule.next(now, false);
    check(early.kind == SchedulePicture::Kind::None && schedule.slot_due() > now && schedule.busy(),
          "unlimited: a slot before the reference waits for it");
    check(schedule.take_counts().waited_slots == 1u, "the wait counted");
}

// A stall skips the slots it missed instead of bunching them.
void test_stall() {
    SimDisplay display;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(3u, 0);
    display.rate = 240.0;
    display.period = kFrequency / 240;
    const std::int64_t now = kFrequency;
    arrive(schedule, now, now, 0, true);
    const std::int64_t due = schedule.slot_due();
    (void)schedule.take_counts();
    const SchedulePicture p = schedule.next(due + 5 * display.period, false);
    check(p.kind != SchedulePicture::Kind::None, "a stalled slot is served");
    check(schedule.slot_due() == due + 6 * display.period, "the next slot after the stall, on the grid");
    check(schedule.take_counts().late_slots == 5u, "five slots counted late");
}

// PW13: in-between pictures turned off (configure(0): no slot clock) while a sequence with generated pictures still plays.
// Its waits and a stall's skip count in game steps, never in a slot length of 0 (a divide by zero: the render thread's
// crash): its slots are served, a step apart, and its frame ends it.
void test_no_slot_clock_left() {
    SimDisplay display;
    display.rate = 240.0;
    display.period = kFrequency / 240;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(3u, 0);
    std::int64_t now = kFrequency;
    arrive(schedule, now, now, now - kFrequency / 500, true);
    check(schedule.sequence().active && schedule.sequence().generated != 0u, "a sequence with generated pictures plays");
    schedule.configure(0u, now);
    check(schedule.slot_period() == 0, "in-between pictures off: no slot clock");
    std::size_t served = 0;
    bool frame = false;
    std::int64_t last = 0;
    bool spaced = true;
    // At its slot, then far past it (a stall of 20 steps): neither divides by the slot length.
    for (int i = 0; i < 16 && !frame; ++i) {
        now = std::max(now, schedule.slot_due()) + (i == 2 ? 20 * static_cast<std::int64_t>(kStep) : 0);
        const SchedulePicture p = schedule.next(now, false);
        if (p.kind == SchedulePicture::Kind::Generated || p.kind == SchedulePicture::Kind::Frame) {
            ++served;
            spaced &= last == 0 || p.slot > last;
            last = p.slot;
            frame = p.kind == SchedulePicture::Kind::Frame;
            if (p.kind == SchedulePicture::Kind::Generated) schedule.generated_drawn(0u, true);
        }
    }
    char what[160];
    std::snprintf(what, sizeof what, "no slot clock left: %zu pictures served, slots rising %d, its frame shown %d", served,
                  spaced ? 1 : 0, frame ? 1 : 0);
    check(served > 0u && spaced && frame, what);
    check(schedule.slot_due() > now && schedule.slot_due() - now <= static_cast<std::int64_t>(kStep) + 1,
          "after the stall the next slot is a game step on at most");
}

// ST: the clock goes back (a clock stepped back, a reading from another core's counter): the slot clock, now a second
// ahead of it, starts again at the first picture from now, counted once, where waiting for it showed no picture for a
// second while the game went on. On timed vblanks at 144 Hz and on a swap chain that tears.
void test_clock_steps_back() {
    for (const bool timed : {true, false}) {
        SimDisplay display = display_at(144.0, timed);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
        const Run before = run(schedule, 120, kFrequency, {kFrequency / 500});
        (void)schedule.take_counts();
        // The next run's clock reads a second earlier than the last list's step.
        const std::int64_t back = before.steps.back() - kFrequency;
        const Run after = run(schedule, 60, back, {kFrequency / 500});
        const ScheduleCounts counts = schedule.take_counts();
        std::size_t first_second = 0;
        for (const Shown& s : after.shown) first_second += s.picture.slot < back + kFrequency / 2 ? 1u : 0u;
        const Evenness e = evenness(after, after.shown.size() / 4, 1, timed ? &display : nullptr);
        char what[200];
        std::snprintf(what, sizeof what,
                      "%s 144 Hz, the clock a second back: %zu pictures in the half second after (of %zu), clock restarts "
                      "%llu, rising %d, early %zu, frames once %d",
                      timed ? "timed" : "tearing", first_second, after.shown.size(),
                      static_cast<unsigned long long>(counts.clock_steps), e.rising ? 1 : 0, e.early, e.frames_once ? 1 : 0);
        check(first_second > 50u && counts.clock_steps == 1u && e.rising && e.early == 0u && e.frames_once, what);
    }
}

// ST: one list whose step moment reads 10 s ahead (a corrupt moment, a step clock read from another counter): its
// pictures show in the half second after, where a slot clock left 10 s ahead would show nothing until the moment came.
// start() takes no moment after the list's arrival, and begin_waiting() keeps the slot clock within a slot (a display
// lead on vblanks) of now: with either alone the pictures still show. At 120 Hz timed (a locked rate) and 144 Hz tearing.
void test_moment_far_ahead() {
    for (const bool timed : {true, false}) {
        const double refresh = timed ? 120.0 : 144.0;
        SimDisplay display = display_at(refresh, timed);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(refresh), 0);
        const Run before = run(schedule, 120, kFrequency, {kFrequency / 500});
        (void)schedule.take_counts();
        // The next list: arrived 2 ms after its step, its moment read 10 s ahead.
        const std::int64_t step = before.steps.back() + static_cast<std::int64_t>(std::llround(kStep));
        std::int64_t now = std::max(step + kFrequency / 500, schedule.slot_due());
        if (schedule.waiting()) schedule.begin_waiting(now);
        display.now = now;
        schedule.start(now, now, step + 10 * kFrequency, false);
        std::size_t shown = 0;
        for (int i = 0; i < 400 && now < step + kFrequency / 2; ++i) {
            const std::int64_t due = schedule.busy() ? schedule.slot_due() : now + kFrequency / 1000;
            now = std::max(now + 1, std::min(due, now + kFrequency / 100));
            display.now = now;
            SchedulePicture picture = schedule.next(now, false);
            if (picture.kind == SchedulePicture::Kind::Begin) {
                schedule.begin_waiting(now);
                picture = schedule.next(now, false);
            }
            shown += picture.kind == SchedulePicture::Kind::Generated || picture.kind == SchedulePicture::Kind::Frame ? 1u : 0u;
        }
        const ScheduleCounts counts = schedule.take_counts();
        char what[200];
        std::snprintf(what, sizeof what, "%s %.0f Hz, a list's moment 10 s ahead: %zu pictures in the half second after, "
                      "clock restarts %llu", timed ? "timed" : "tearing", refresh, shown,
                      static_cast<unsigned long long>(counts.clock_steps));
        check(shown >= 2u, what);
    }
}

// ST: no NaN or infinity in a picture's t or slot from a present rate that is not a number (a corrupt setting) or
// infinite and negative: the rate floors at 61 a second, every t finite and in [0, 1.5], every slot rising.
void test_rate_not_a_number() {
    for (const double rate : {std::numeric_limits<double>::quiet_NaN(), -std::numeric_limits<double>::infinity(), -5.0}) {
        SimDisplay display = display_at(144.0, false);
        display.rate = rate;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(1u, 0);
        const Run r = run(schedule, 240, kFrequency, {kFrequency / 500});
        bool finite = !r.shown.empty();
        for (const Shown& s : r.shown) {
            finite &= std::isfinite(s.picture.t) && s.picture.t >= 0.0 && s.picture.t <= 1.5 && std::isfinite(s.lead);
        }
        const Evenness e = evenness(r, r.shown.size() / 4, 1, nullptr);
        char what[160];
        std::snprintf(what, sizeof what, "present rate %g: %zu pictures, every t finite %d, slots rising %d, early %zu", rate,
                      r.shown.size(), finite ? 1 : 0, e.rising ? 1 : 0, e.early);
        check(finite && e.rising && e.early == 0u && schedule.slot_period() > 0, what);
    }
}

// ST: focus lost or the machine asleep, no list and no picture for 10 s (and an hour, a laptop's lid), then play goes on:
// no run of pictures to catch up (a spiral), the slots a slot apart from the first, no frame twice, none early; the slots
// missed are counted late, not drawn. At 60, 120, 144, 165, 240 and 360 Hz on timed vblanks, and at 144 tearing.
void test_resume_after_stall() {
    struct Case {
        double refresh;
        bool timed;
    };
    const Case cases[] = {{60.0, true}, {120.0, true}, {144.0, true}, {165.0, true}, {240.0, true}, {360.0, true},
                          {144.0, false}};
    for (const Case& c : cases) {
        for (const std::int64_t away : {10 * kFrequency, 3600 * kFrequency}) {
            SimDisplay display = display_at(c.refresh, c.timed);
            FrameSchedule schedule(display, kFrequency);
            const unsigned generated = interpolated_frames_per_game_frame(c.refresh);
            schedule.configure(generated, 0);
            const Run before = run(schedule, 120, kFrequency, {kFrequency / 500});
            const std::int64_t back = before.steps.back() + away;
            const Run after = run(schedule, 120, back, {kFrequency / 500});
            const std::int64_t slot = generated == 0u ? static_cast<std::int64_t>(kStep) - 1
                                                      : std::max<std::int64_t>(1, schedule.slot_period() - 1);
            const Evenness e = evenness(after, 0, generated == 0u ? 1 : slot, c.timed ? &display : nullptr);
            // The first 100 ms after the return: no more pictures than its slots.
            std::size_t burst = 0;
            for (const Shown& s : after.shown) burst += s.picture.slot < back + kFrequency / 10 ? 1u : 0u;
            const double most = (generated == 0u ? kGameStepRate : 1.0 / (static_cast<double>(slot) / kFrequency)) * 0.1 + 2.0;
            char what[220];
            std::snprintf(what, sizeof what,
                          "%.0f Hz %s, %.0f s away: %zu pictures in the 100 ms after (at most %.0f), slots a slot apart "
                          "%d, frames once %d, early %zu",
                          c.refresh, c.timed ? "timed" : "tearing", static_cast<double>(away) / kFrequency, burst, most,
                          e.rising ? 1 : 0, e.frames_once ? 1 : 0, e.early);
            check(!after.shown.empty() && static_cast<double>(burst) <= most && e.rising && e.frames_once &&
                      e.early == 0u,
                  what);
        }
    }
}

// PW3/ST: a variable refresh display (cap 144) whose limit jitters each list (120.5 to 165 Hz, the cap's 144 above it)
// with the lists' lateness jittering 1 to 6 ms: the slots never come closer than the cap allows (a clock started again
// from now kept a slot after the last picture), every list's frame shows on the slot nearest t = 1, none early.
void test_variable_jitter() {
    std::vector<double> limits;
    std::mt19937 random(20261213u);
    std::uniform_real_distribution<double> any(120.5, 165.0);
    for (int i = 0; i < 97; ++i) limits.push_back(any(random));
    std::vector<std::int64_t> late;
    for (int i = 0; i < 64; ++i) late.push_back(kFrequency / 1000 + (i * 29 % 64) * (kFrequency / 12'800));  // 1-6 ms
    SimDisplay display = display_at(144.0, false);
    display.vsync_on = true;
    display.variable = true;
    display.cap = 144.0;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
    const Run r = run(schedule, 1200, kFrequency, late, kFrequency / 2000, true, nullptr, kStep, &display, &limits);
    const auto closest = static_cast<std::int64_t>(static_cast<double>(kFrequency) / 144.0);
    std::size_t close = 0;
    for (std::size_t i = 1; i < r.shown.size(); ++i) {
        close += !r.shown[i].picture.flush && r.shown[i].picture.slot - r.shown[i - 1].picture.slot < closest ? 1u : 0u;
    }
    const Evenness e = evenness(r, r.shown.size() / 4, 1, nullptr);
    std::size_t lists = 0, real = 0;
    for (std::size_t list = 300; list < 1190; ++list) {
        ++lists;
        bool shown = false;
        for (const Shown& s : r.shown) {
            shown |= s.frame == static_cast<int>(list) && s.picture.kind == SchedulePicture::Kind::Frame && !s.picture.flush;
        }
        real += shown ? 1u : 0u;
    }
    char what[220];
    std::snprintf(what, sizeof what,
                  "variable refresh, limit jittering 120.5-165 under a cap of 144, 1-6 ms lateness: %zu slots closer than "
                  "the cap, real frames %zu of %zu lists, %zu more than half a slot from t = 1, early %zu",
                  close, real, lists, e.edge_wrong, e.early);
    check(close == 0u && real * 100u >= lists * 97u && e.edge_wrong == 0u && e.early == 0u && e.frames_once, what);
}

// A list in before its reference while a sequence plays waits (N-1084); a second list before it began makes it begin;
// a slot past the reference begins it.
void test_waiting() {
    SimDisplay display;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(1u, 0);
    std::int64_t now = kFrequency;
    arrive(schedule, now, now, now - kFrequency / 500, false);
    check(schedule.sequence().active && !schedule.waiting(), "nothing playing: the first sequence begins at once");
    const std::int64_t first = schedule.sequence().frame_qpc;
    const std::int64_t next_step = now - kFrequency / 500 + static_cast<std::int64_t>(kStep);
    now = next_step + kFrequency / 10'000;  // in 0.1 ms after its step, before its reference
    arrive(schedule, now, now, next_step, false);
    check(schedule.waiting() && schedule.sequence().frame_qpc == first, "a list in early waits; the one before plays on");
    // A slot due before the waiting reference is the playing sequence's.
    SchedulePicture p = schedule.next(schedule.slot_due(), false);
    check(p.kind != SchedulePicture::Kind::Begin, "a slot before the reference: the playing sequence's picture");
    // Past the reference: Begin.
    for (int i = 0; i < 8 && p.kind != SchedulePicture::Kind::Begin; ++i) {
        p = schedule.next(std::max(schedule.slot_due(), now), false);
        if (p.kind == SchedulePicture::Kind::Generated) schedule.generated_drawn(0u, true);
    }
    check(p.kind == SchedulePicture::Kind::Begin, "a slot past the reference begins the waiting sequence");
    (void)schedule.supersede();
    schedule.begin_waiting(p.slot);
    check(!schedule.waiting() && schedule.sequence().frame_qpc != first, "the waiting sequence plays");
    const ScheduleCounts counts = schedule.take_counts();
    check(counts.started == 2u, "two sequences started");
}

// The GPU governor: generated pictures that do not fit in nine tenths of a step are dropped once its warm second and
// 30 sequences have passed, and come back 120 sequences after they fit again. The old path beside the arbiter
// (--diagnostics old-governors) until G2.5's measures hold.
void test_gpu_governor() {
    SimDisplay display;
    display.old_path = true;
    display.gpu_ms = 10.0;  // 15 ms budget at 60 steps: the frame and one picture do not fit
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(1u, kFrequency);
    std::int64_t now = kFrequency;
    unsigned generated = 1;
    int sequences = 0;
    for (; sequences < 200 && generated != 0u; ++sequences) {
        now += static_cast<std::int64_t>(kStep);
        arrive(schedule, now, now, 0, true);
        generated = schedule.sequence().generated;
    }
    check(generated == 0u, "over budget: no generated pictures");
    check(sequences > 60, "not before the warm second");
    display.gpu_ms = 2.0;
    int back = 0;
    for (; back < 400 && generated == 0u; ++back) {
        now += static_cast<std::int64_t>(kStep);
        arrive(schedule, now, now, 0, true);
        generated = schedule.sequence().generated;
    }
    check(generated == 1u, "under budget again: the generated picture back");
    check(back >= 120, "not before 120 sequences");
    check(display.suspended == 0u, "no upscaler to suspend");

    SimDisplay upscaled;
    upscaled.old_path = true;
    upscaled.gpu_ms = 10.0;
    upscaled.temporal = true;
    FrameSchedule with_upscaler(upscaled, kFrequency);
    with_upscaler.configure(1u, kFrequency);
    now = kFrequency;
    for (int i = 0; i < 100; ++i) {
        now += static_cast<std::int64_t>(kStep);
        arrive(with_upscaler, now, now, 0, true);
    }
    check(upscaled.suspended > 0u, "temporal upscaling on generated pictures suspended when none fits");
}

// The cadence governor (fed by each step's present request): game frames late by the render thread's generated
// pictures take them away; late by the game's own work (no waits on the render thread), a probe takes them away for a
// second and gives them back.
void test_cadence_governor() {
    {
        SimDisplay display;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(1u, 0);
        std::uint64_t waited = static_cast<std::uint64_t>(kStep);
        // Every frame two steps apart (one missed), the game waiting on the render thread a step each time, and each
        // generated picture a step of the render thread's time.
        (void)run(schedule, 200, kFrequency, {kFrequency / 500}, static_cast<std::int64_t>(kStep), true, &waited,
                  2.0 * kStep);
        check(schedule.cadence_cap() == 0u, "misses the generated pictures caused: none left");
        check(schedule.take_counts().cadence_drops >= 1u, "counted as a drop");
    }
    {
        SimDisplay display;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(1u, 0);
        std::uint64_t waited = 0;
        const Run r = run(schedule, 400, kFrequency, {kFrequency / 500}, kFrequency / 2000, true, &waited, 2.0 * kStep);
        (void)r;
        check(schedule.cadence_cap() == kUnboundedGeneratedFrames, "the game's own misses: generated pictures kept");
        check(schedule.sequence().generated == 1u, "and the last sequence has its picture");
    }
}

// The walk's history: motion from the picture walked before on the same pair of frames, across sequences from the
// frame before's end, and a new history after a cut or a gap.
void test_walk_pairing() {
    SimDisplay display;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(1u, 0);
    int a = 0, b = 0, c = 0, d = 0;
    arrive(schedule, kFrequency, kFrequency, 0, true);
    ScheduleWalk w = schedule.walk_time(&a, nullptr, false, 0.5f, true);
    check(w.reset, "nothing walked before: a new history");
    schedule.walked(&a, 0.5f);
    w = schedule.walk_time(&a, nullptr, false, 1.0f, true);
    check(!w.reset && w.t_prev == 0.5f, "the same pair: motion from t = 1/2");
    schedule.walked(&a, 1.0f);
    // P-377: the same list again at the t it was walked at has no picture before it on its clock: a new history, so it
    // does not draw what its first walk drew (the R3.2a double walk). Play never asks for one (lists_walked_twice_at_one_t).
    check(schedule.walk_time(&a, nullptr, false, 1.0f, false).reset, "the same list at the same t: a new history");
    arrive(schedule, kFrequency * 2, kFrequency * 2, 0, true);
    w = schedule.walk_time(&b, &a, false, 0.5f, true);
    check(!w.reset && w.t_prev == 0.0f, "the next pair from its frame before's end: t = 0");
    w = schedule.walk_time(&b, &a, true, 0.5f, true);
    check(w.reset, "a camera cut: a new history");
    schedule.walked(&b, 0.75f);
    arrive(schedule, kFrequency * 3, kFrequency * 3, 0, true);
    w = schedule.walk_time(&c, &b, false, 0.25f, true);
    check(!w.reset && w.t_prev == -0.25f, "a pair replaced at t = 3/4: motion from t - 1 on the next");
    w = schedule.walk_time(&d, &a, false, 0.25f, true);
    check(w.reset, "skipped lists: a new history");
    const ScheduleCounts counts = schedule.take_counts();
    check(counts.history_carried == 1u && counts.history_resets == 3u, "history carried and reset counted");
    schedule.forget();
    check(schedule.walk_time(&c, &b, false, 0.5f, false).reset, "a lost device forgets the pairing");
    check(!schedule.busy(), "a lost device forgets the sequences");
}

// Sequences that passed with no picture walked (a machine short of time) keep the history: up to kMostStepsApart of them,
// the motion as long as the steps the two lists are apart; past that, or with another list between, a new one.
void test_walk_pairing_over_missed_sequences() {
    SimDisplay display;
    int a = 0, b = 0;
    for (unsigned missed = 0u; missed <= 5u; ++missed) {
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(1u, 0);
        arrive(schedule, kFrequency, kFrequency, 0, true);
        schedule.walked(&a, 0.75f);
        for (unsigned i = 0; i <= missed; ++i) {
            arrive(schedule, kFrequency * (2 + static_cast<std::int64_t>(i)), kFrequency * (2 + static_cast<std::int64_t>(i)), 0, true);
        }
        const ScheduleWalk w = schedule.walk_time(&b, &a, false, 0.5f, true, 2.0f);
        const bool kept = missed + 1u <= kMostStepsApart;
        check(w.reset != kept, kept ? "one to three missed sequences: the history is kept" : "more missed than that: a new history");
        check(!kept || w.t_prev == -0.5f, "the motion spans the steps between the two lists");
    }
}

// A new present rate starts both governors over; a rate with no generated pictures leaves no slot clock.
void test_configure() {
    SimDisplay display;
    display.gpu_ms = 10.0;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(1u, 0);
    check(display.resets == 1u, "a new configuration resets the measured GPU time");
    std::int64_t now = 2 * kFrequency;
    for (int i = 0; i < 100; ++i) {
        now += static_cast<std::int64_t>(kStep);
        arrive(schedule, now, now, 0, true);
    }
    check(schedule.gpu_cap() == 0u, "capped");
    schedule.configure(1u, now);
    check(schedule.gpu_cap() == 0u && display.resets == 1u, "the same configuration changes nothing");
    schedule.configure(3u, now);
    check(schedule.gpu_cap() == kUnboundedGeneratedFrames && display.resets == 2u, "a new one starts over");
    schedule.configure(0u, now);
    check(schedule.slot_period() == 0 && !schedule.unbounded(), "none: no slot clock");
    arrive(schedule, now, now, 0, true, true);
    check(schedule.sequence().generated == 0u, "stopping: no generated pictures");
}

// Rate steps: on a 240 Hz display three generated pictures show 240 Hz, two show 120 Hz (every second vblank) as one
// does; the step down is the most below that present lower, so from three it is two.
void test_rate_steps() {
    SimDisplay display;
    display.rate = 240.0;
    display.period = kFrequency / 240;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(3u, 0);
    check(std::abs(schedule.rate_with(3u) - 240.0) < 0.5, "three: 240 Hz");
    check(std::abs(schedule.rate_with(2u) - 120.0) < 0.5, "two: every second vblank, 120 Hz");
    check(std::abs(schedule.rate_with(1u) - 120.0) < 0.5, "one: 120 Hz");
    check(schedule.step_down(3u) == 2u, "down from three: two (120 Hz)");
    check(schedule.step_down(2u) == 0u && schedule.step_down(1u) == 0u, "down from two or one: none");
    check(schedule.step_up(0u) == 1u, "up from none: one");
    check(schedule.step_up(1u) == 3u, "up from one: three");
}

// G2.3.5: variable refresh, told by the system or proved from the presents (render/variable_refresh.h).

// Presents held `held` ticks apart from `from` on a display of `mode_hz`, each shown at the first refresh after its call
// (fixed: the vblanks every mode period from `vblank0`) or 1 ms after its call (variable: the refresh follows the present),
// each moment off by up to `jitter` ticks as a stamp is; the question hears of each (its id, call, held period, shown).
struct ProofPresents {
    double mode_hz = 144.0;
    bool variable = false;
    std::int64_t held = 0;
    std::int64_t jitter = kFrequency / 20000;  // 50 us
    std::int64_t vblank0 = 777;
    std::uint64_t id = 0;
    std::int64_t now = kFrequency;
    std::mt19937 random{20261124u};

    [[nodiscard]] std::int64_t mode() const { return std::llround(static_cast<double>(kFrequency) / mode_hz); }
    void present(RefreshQuestion& question, int count, std::int64_t spacing = 0) {
        std::uniform_int_distribution<std::int64_t> noise(-jitter, jitter);
        for (int i = 0; i < count; ++i) {
            now += spacing != 0 ? spacing : held;
            const std::int64_t period = mode();
            const std::int64_t shown =
                variable ? now + kFrequency / 1000 : vblank0 + ((now - vblank0) / period + 1) * period;
            question.presented(++id, now, held);
            question.shown(id, shown + noise(random));
        }
    }
};

// Proof 1, point 5 (Windows' frame statistics) and point 7 (Vulkan's present-completion stamps): the decision as a unit at
// the head's sample rates. A fixed display (each picture on whole refreshes: a composed window is one too) answers fixed,
// a variable one variable, after 120 counted presents at the probe rate. A machine with no tearing support answers fixed
// whatever the presents show. Each of the five events asks again: (a) to (d) through ask (the hosts' g_display_recheck,
// the renderers' monitor_changed), (e) when 120 presents counted no longer fit the answer held.
void test_refresh_proof() {
    for (const double mode_hz : {60.0, 75.0, 82.37, 100.0, 120.0, 144.0, 165.0, 240.0, 360.0}) {
        for (const bool variable : {false, true}) {
            RefreshQuestion question;
            ProofPresents presents;
            presents.mode_hz = mode_hz;
            presents.variable = variable;
            question.ask(presents.mode());
            presents.held = presents.mode() + presents.mode() / 4;
            char what[160];
            std::snprintf(what, sizeof what, "%.2f Hz %s: probing before an answer", mode_hz, variable ? "variable" : "fixed");
            check(question.probing(true, true) && !question.probing(true, false) && !question.probing(false, true), what);
            presents.present(question, 150);
            const RefreshKind want = variable ? RefreshKind::kVariable : RefreshKind::kFixed;
            std::snprintf(what, sizeof what, "%.2f Hz %s: the presents prove it", mode_hz, variable ? "variable" : "fixed");
            check(question.proved() == want && !question.probing(true, true), what);
            std::snprintf(what, sizeof what, "%.2f Hz %s: no tearing support answers fixed", mode_hz,
                          variable ? "variable" : "fixed");
            check(question.varies(true) == variable && !question.varies(false), what);
            // (e): the other kind's presents, counted at the probe rate, ask again; then they prove the other kind.
            presents.variable = !variable;
            const RefreshKind other = variable ? RefreshKind::kFixed : RefreshKind::kVariable;
            bool asked_again = false;
            for (int i = 0; i < 480 && question.proved() != other; ++i) {
                presents.present(question, 1);
                asked_again |= question.proved() == RefreshKind::kUnknown && question.probing(true, true);
            }
            std::snprintf(what, sizeof what, "%.2f Hz %s: statistics that no longer fit ask again, then prove the other",
                          mode_hz, variable ? "variable" : "fixed");
            check(asked_again && question.proved() == other, what);
            // (a) to (d): ask.
            question.ask(presents.mode());
            std::snprintf(what, sizeof what, "%.2f Hz: an event asks again", mode_hz);
            check(question.proved() == RefreshKind::kUnknown && question.probing(true, true), what);
        }
    }
    // Row 863: with a limit of 60 on a mode over 120 Hz the pacer holds the limit, not the probe's rate (paced_proof_rate):
    // 2.4 mode periods at 144 Hz, 2.75 at 165. The proof still answers, both ways.
    for (const double mode_hz : {90.0, 100.0, 144.0, 165.0, 200.0}) {
        for (const bool variable : {false, true}) {
            RefreshQuestion question;
            ProofPresents presents;
            presents.mode_hz = mode_hz;
            presents.variable = variable;
            question.ask(presents.mode(), std::llround(static_cast<double>(kFrequency) / kRangeLowestHz));
            const float paced = paced_proof_rate(60.0f, question.probe_hz(kFrequency));
            presents.held = std::llround(static_cast<double>(kFrequency) / paced);
            presents.present(question, 200);
            char what[160];
            std::snprintf(what, sizeof what, "%.0f Hz %s at 60 pictures: the presents prove it", mode_hz,
                          variable ? "variable" : "fixed");
            check(question.proved() == (variable ? RefreshKind::kVariable : RefreshKind::kFixed), what);
            // A limit under the range (30) says nothing: the answer held stands.
            presents.variable = !variable;
            presents.held = kFrequency / 30;
            presents.present(question, 600);
            std::snprintf(what, sizeof what, "%.0f Hz: presents under the range never count", mode_hz);
            check(question.proved() == (variable ? RefreshKind::kVariable : RefreshKind::kFixed), what);
        }
    }
    // A composed window on a variable display: the compositor shows each picture at its own fixed refresh.
    {
        RefreshQuestion question;
        ProofPresents presents;
        presents.mode_hz = 165.0;
        question.ask(presents.mode());
        presents.held = presents.mode() + presents.mode() / 4;
        presents.present(question, 150);
        check(question.proved() == RefreshKind::kFixed && !question.varies(true), "a composed window answers fixed");
    }
    // Shown moments with the stamp's jitter at 240 Hz and twice that: a quarter of a period of noise answers nothing
    // wrong (no present fits one kind and not the other, so none is counted).
    {
        RefreshQuestion question;
        ProofPresents presents;
        presents.mode_hz = 240.0;
        presents.jitter = presents.mode() / 4;
        question.ask(presents.mode());
        presents.held = presents.mode() + presents.mode() / 4;
        presents.present(question, 600);
        check(question.proved() != RefreshKind::kVariable, "a fixed display under heavy stamp noise never answers variable");
    }
    // A window whose presents are never reported (hidden, a remote session): the probe stops after its presents, no
    // answer (fixed), until asked again.
    {
        RefreshQuestion question;
        const std::int64_t mode = std::llround(kFrequency / 144.0);
        question.ask(mode);
        for (int i = 1; i < RefreshQuestion::kProbePresents; ++i) question.presented(static_cast<std::uint64_t>(i), i * mode, mode);
        const bool still = question.probing(true, true);
        question.presented(static_cast<std::uint64_t>(RefreshQuestion::kProbePresents), RefreshQuestion::kProbePresents * mode, mode);
        const bool stopped = !question.probing(true, true) && !question.varies(true);
        question.ask(mode);
        check(still && stopped && question.probing(true, true), "an unreported window stops probing after its presents");
    }
    // A renderer that cannot hear a present shown (Vulkan with neither present wait nor present timing: NVIDIA's Linux
    // driver) never holds presents for the proof: they would never be counted (P-363).
    {
        RefreshQuestion question;
        question.ask(std::llround(kFrequency / 60.0));
        check(question.probing(true, true, true) && !question.probing(true, true, false),
              "no present wait and no present timing: no probe");
    }
    // A probe under the game's 60 steps a second holds them back: none on a mode under 75 Hz (P-363).
    check(!probe_keeps_steps(60.0, 60.0) && !probe_keeps_steps(59.96, 60.0) && !probe_keeps_steps(72.0, 60.0),
          "60, 59.96 and 72 Hz: the probe (48 to 57.6 Hz) would hold the steps back");
    check(probe_keeps_steps(75.0, 60.0) && probe_keeps_steps(120.0, 60.0) && probe_keeps_steps(240.0, 60.0),
          "75 Hz and up: the probe keeps 60 steps a second");
    check(!probe_keeps_steps(0.0, 60.0), "no mode known: no probe");
    // Point 7: what Vulkan's present timing says outright, and the system's word over the presents'.
    check(vulkan_refresh_kind(std::numeric_limits<std::uint64_t>::max(), 4166667u) == RefreshKind::kVariable,
          "refreshInterval UINT64_MAX: variable");
    check(vulkan_refresh_kind(4166667u, 4166667u) == RefreshKind::kFixed, "refreshInterval = refreshDuration: fixed");
    check(vulkan_refresh_kind(0u, 4166667u) == RefreshKind::kUnknown && vulkan_refresh_kind(8333333u, 4166667u) == RefreshKind::kUnknown,
          "refreshInterval 0 (or another value): the presents decide");
    check(refresh_varies(true, RefreshKind::kFixed, RefreshKind::kVariable) == false &&
              refresh_varies(true, RefreshKind::kVariable, RefreshKind::kFixed) &&
              refresh_varies(true, RefreshKind::kUnknown, RefreshKind::kVariable) &&
              !refresh_varies(true, RefreshKind::kUnknown, RefreshKind::kUnknown),
          "the system's answer over the presents', not known taken as fixed");
    {
        RefreshQuestion question;
        question.ask(std::llround(kFrequency / 144.0));
        question.told(RefreshKind::kVariable, 1.0 / 144.0);
        check(!question.probing(true, true) && question.varies(true), "a system that says it: no probe");
    }
    // Point 6: Android's hasArrSupport as it answers, never asked below API level 36.
    check(android_refresh_kind(36, true) == RefreshKind::kVariable && android_refresh_kind(37, true) == RefreshKind::kVariable,
          "Android 16 and up: hasArrSupport true is variable");
    check(android_refresh_kind(36, false) == RefreshKind::kFixed, "Android 16: hasArrSupport false is fixed");
    check(android_refresh_kind(35, true) == RefreshKind::kFixed && android_refresh_kind(31, true) == RefreshKind::kFixed,
          "below API 36 the answer is fixed, whatever was fed");
    // A Mac: a range of refresh intervals is variable.
    check(mac_refresh_kind(1.0 / 120.0, 1.0 / 24.0) == RefreshKind::kVariable &&
              mac_refresh_kind(1.0 / 60.0, 1.0 / 60.0) == RefreshKind::kFixed &&
              mac_refresh_kind(0.0, 0.0) == RefreshKind::kUnknown,
          "macOS: minimum and maximum refresh intervals");
}

// Proof 1, point 1: below the range. Presents slower than the display's longest interval (a machine too slow, a limit under
// the range) never count, so the answer held is not judged again from them; fed to the schedule with the answer variable
// (the pacer's clock at the cap), after 10 such pictures and after 1000 no slot is planned twice, no list's frame is shown
// twice and the lead stays the cap's slot's share of a step (PW3: 138 is off a multiple of 60), as inside the range.
void test_below_range() {
    for (const bool variable : {false, true}) {
        RefreshQuestion question;
        ProofPresents presents;
        presents.variable = variable;
        question.ask(presents.mode());
        presents.held = presents.mode() + presents.mode() / 4;
        presents.present(question, 150);
        const RefreshKind answer = question.proved();
        presents.variable = !variable;  // what slow presents show must not matter
        presents.held = 0;              // the pacer held none
        presents.present(question, 1000, kFrequency / 30);
        presents.held = kFrequency / 30;  // or held to a rate under half the mode's
        presents.present(question, 1000);
        check(question.proved() == answer, "presents below the range are never counted");
    }
    const std::vector<std::int64_t> steady{kFrequency / 500};
    for (const int slow : {10, 1000}) {
        SimDisplay display = display_at(144.0, false);
        display.vsync_on = true;
        display.variable = true;
        display.cap = 138.0;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(138.0), 0);
        const Run inside = run(schedule, 300, kFrequency, steady);
        // Each picture 30 ms of the render thread: under 34 a second, below any range's lowest rate read (48 Hz).
        const Run below = run(schedule, slow, inside.steps.back() + static_cast<std::int64_t>(kStep), steady,
                              kFrequency * 3 / 100);
        const Evenness e = evenness(below, 0, 1, nullptr);
        const double share = fractional_lead(slot_length(display, 138.0));
        bool lead = true;
        for (const Shown& s : below.shown) lead &= s.nearest && std::abs(s.lead - share) < 1e-12;
        for (const Shown& s : inside.shown) lead &= s.nearest && std::abs(s.lead - share) < 1e-12;
        char what[180];
        std::snprintf(what, sizeof what,
                      "below the range, %d slow lists: slots rising %d, frames once %d, lead the cap's share %d", slow,
                      e.rising ? 1 : 0, e.frames_once ? 1 : 0, lead ? 1 : 0);
        check(e.rising && e.frames_once && lead && !below.shown.empty(), what);
    }
}

// Proof 1, point 2: the cap is one over (the shortest interval + the margin), the margin the 99.9th percentile of the
// precise wait's lateness, 1/3600 s until 1000 waits are in.
void test_refresh_cap() {
    check(std::abs(variable_refresh_cap_hz(1.0 / 240.0, kStartMarginSeconds) - 225.0) < 1e-9,
          "240 Hz with the start margin: 225 Hz");
    check(std::abs(variable_refresh_cap_hz(1.0 / 144.0, 0.0) - 144.0) < 1e-9 && variable_refresh_cap_hz(0.0, 0.001) == 0.0,
          "no margin: the shortest interval's rate; no interval: no cap");
    galaxy::WaitLateness lateness;
    for (int i = 0; i < 999; ++i) lateness.add(20);
    check(lateness.percentile_999_s(kStartMarginSeconds) == kStartMarginSeconds, "under 1000 waits: the start margin");
    lateness.add(3000);
    check(std::abs(lateness.percentile_999_s(kStartMarginSeconds) - 30e-6) < 1e-12,
          "999 waits 20 us late and one 3 ms: the 99.9th percentile is 30 us (its step's top)");
    for (int i = 0; i < 10; ++i) lateness.add(3000);
    check(lateness.percentile_999_s(kStartMarginSeconds) > 3e-3, "ten waits in 1010 3 ms late: the margin covers them");
    lateness.reset();
    check(lateness.count() == 0u && lateness.percentile_999_s(kStartMarginSeconds) == kStartMarginSeconds,
          "a display change measures again");
    const double cap = variable_refresh_cap_hz(1.0 / 144.0, 30e-6);
    check(cap < 144.0 && 1.0 / cap - 1.0 / 144.0 > 29e-6, "the cap's period is the shortest interval and the margin");
}

// Proof 1, point 4: under variable refresh the step is never locked to the display, at 60, 120, 180 and 240 Hz, in each
// of step_lock_refreshes' three callers (Windows' frame phase, Android's and Linux's grid, Apple's display link on the
// same grid); under a fixed display it locks.
void test_variable_step_unlocked() {
    constexpr std::int64_t kGameNs = 16666667;
    for (const int hz : {60, 120, 180, 240}) {
        const std::int64_t refresh = std::llround(1e9 / hz);
        char what[160];
        for (const bool in_between : {false, true}) {
            std::snprintf(what, sizeof what, "%d Hz: step_lock_refreshes 0 under variable, %d under fixed", hz, hz / 60);
            check(galaxy::step_lock_refreshes(kGameNs, refresh, in_between, true) == 0 &&
                      galaxy::step_lock_refreshes(kGameNs, refresh, in_between, false) == hz / 60,
                  what);
            galaxy::VsyncGrid grid;
            for (int i = 0; i < 240; ++i) grid.note(1000000000 + i * refresh, 0);
            std::int64_t slot = 0, frame_period = 0;
            const std::int64_t now = grid.vsync_ns + 1000;
            std::snprintf(what, sizeof what, "%d Hz: the grid's next_slot locks under fixed only", hz);
            check(grid.next_slot(kGameNs, 0, now, in_between, false, slot, frame_period) &&
                      !grid.next_slot(kGameNs, 0, now, in_between, true, slot, frame_period),
                  what);
            galaxy::host::FramePhase fixed_phase;
            galaxy::host::FramePhase variable_phase;
            const std::int64_t last = 5'000'000'000;
            // A refresh 3 ms off the cadence: a locked step moves its start toward it.
            const galaxy::host::DisplayRefresh fixed{last + 3'000'000, refresh, false};
            const galaxy::host::DisplayRefresh variable{last + 3'000'000, refresh, true};
            std::snprintf(what, sizeof what, "%d Hz: the frame phase follows the host's clock under variable", hz);
            check(variable_phase.next_start(last, 2'000'000, kGameNs, variable, in_between) == last + kGameNs &&
                      fixed_phase.next_start(last, 2'000'000, kGameNs, fixed, in_between) != last + kGameNs,
                  what);
        }
    }
}

// G2.3 proof 1: the picture interval published to the host (present_clock.h g_slot_period_qpc) is slot_period() as the
// display model leaves it: on a vblank grid the slot's vblanks, under variable refresh one over the pacer's rate at the
// cap, and 0 with no slot clock (no in-between pictures, an unlimited rate). Each case starts from a value no schedule
// writes, so a schedule that publishes nothing fails.
void test_published_interval() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    constexpr std::int64_t kUnwritten = -1;
    {
        SimDisplay display = display_at(240.0, true);
        display.rate = 120.0;
        g_slot_period_qpc.store(kUnwritten);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
        (void)run(schedule, 120, kFrequency, steady);
        check(schedule.slot_period() == 2 * display.period, "120 Hz on a 240 Hz grid: a slot is two vblanks");
        check(g_slot_period_qpc.load() == schedule.slot_period(), "the vblank grid's slot length is published");
        schedule.configure(0u, 3 * kFrequency);
        check(schedule.slot_period() == 0 && g_slot_period_qpc.load() == 0, "no in-between pictures: 0 is published");
    }
    {
        SimDisplay display = display_at(144.0, true);
        display.variable = true;
        display.cap = 140.0;
        display.rate = 240.0;
        g_slot_period_qpc.store(kUnwritten);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(140.0), 0);
        (void)run(schedule, 120, kFrequency, steady);
        const auto at_cap = static_cast<std::int64_t>(static_cast<double>(kFrequency) / 140.0);
        check(schedule.slot_period() == at_cap, "variable refresh: a slot is one over the cap");
        check(g_slot_period_qpc.load() == at_cap, "variable refresh: the pacer's slot length is published");
    }
    {
        SimDisplay display;
        display.timed = false;
        display.vsync_on = false;
        display.rate = std::numeric_limits<double>::infinity();
        g_slot_period_qpc.store(kUnwritten);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(kUnboundedGeneratedFrames, 0);
        arrive(schedule, kFrequency, kFrequency, kFrequency - kFrequency / 500, true);
        check(schedule.unbounded() && g_slot_period_qpc.load() == 0, "an unlimited rate: 0 is published");
    }
}

// G2.5: the arbiter (FRAME-MODEL 2.16 target 5).

// The moment `steps` game steps after the first of a run started at kFrequency: where a run goes on from the one before.
std::int64_t steps_on(int steps) {
    return kFrequency + static_cast<std::int64_t>(std::llround(static_cast<double>(steps) * kStep));
}

// The generated pictures of the sequences a run showed, from picture `skip` on: the least, the most, how often it changed.
struct GeneratedSeen {
    unsigned least = kUnboundedGeneratedFrames;
    unsigned most = 0u;
    unsigned changes = 0u;
};
GeneratedSeen generated_seen(const Run& r, std::size_t skip) {
    GeneratedSeen seen;
    for (std::size_t i = skip; i < r.shown.size(); ++i) {
        const unsigned k = r.shown[i].generated;
        seen.least = std::min(seen.least, k);
        seen.most = std::max(seen.most, k);
        if (i > skip && k != r.shown[i - 1u].generated) ++seen.changes;
    }
    return seen;
}

// Proof 9: under variable refresh k is bounded by the cap, not by the mode's rate: a 240 Hz variable display with a cap
// of 224 gives at most 2 generated pictures, its slots still at the cap; a fixed 240 Hz display gives 3.
void test_arbiter_variable_cap() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    {
        SimDisplay display = display_at(240.0, true);
        display.variable = true;
        display.cap = 224.0;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(224.0), 0);
        const Run r = run(schedule, 600, kFrequency, steady);
        const GeneratedSeen seen = generated_seen(r, 0u);
        check(seen.most == 2u && seen.least == 2u, "variable 240 Hz under a cap of 224: 2 generated pictures, never 3");
        check(schedule.slot_period() == static_cast<std::int64_t>(static_cast<double>(kFrequency) / 224.0),
              "and the slots stay at the cap");
    }
    {
        SimDisplay display = display_at(240.0, true);
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(240.0), 0);
        const Run r = run(schedule, 600, kFrequency, steady);
        check(generated_seen(r, 0u).most == 3u, "a fixed 240 Hz display: 3 generated pictures");
    }
}

// Proofs 1 and 2 (I-010): a heavy scene at 144 Hz, 9 ms a generated picture at the whole size, fits its slot only at a
// lower resolution. The display's rate is filled first (k = 2 throughout) and dynamic resolution, given the slot in use
// as its budget, falls to fit: one stable (k, sixteenths) over 3000 pictures. The old path beside it (old-governors)
// gives the pictures up instead. A scene that does not fit even at the floor lowers the resolution to it first, then k.
void test_arbiter_resolution_first() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    {
        SimDisplay display = display_at(144.0, true);
        display.dynres = true;
        display.full_gpu_ms = 9.0;
        display.configured = interpolated_frames_per_game_frame(144.0);
        FrameSchedule schedule(display, kFrequency);
        display.schedule = &schedule;
        schedule.configure(display.configured, 0);
        const Run first = run(schedule, 300, kFrequency, steady);
        const unsigned settled = display.governor.sixteenths();
        const unsigned changes = display.resolution_changes;
        check(settled < 16u && settled >= display.floor16, "144 Hz, 9 ms a picture: the resolution falls to fit the slot");
        check(std::abs(display.budget_ms - 1000.0 / 144.0) < 1e-3, "dynamic resolution's budget is the slot in use");
        const Run more = run(schedule, 1000, steps_on(300), steady);
        check(first.shown.size() + more.shown.size() >= 3000u, "over 3000 pictures");
        const GeneratedSeen seen_first = generated_seen(first, 0u);
        const GeneratedSeen seen_more = generated_seen(more, 0u);
        check(seen_first.least == 2u && seen_more.least == 2u && seen_more.changes == 0u && display.sixteenths_at_k_fall == 0u,
              "the display's rate filled first: k = 2 throughout");
        check(display.governor.sixteenths() == settled && display.resolution_changes == changes,
              "one stable (k, sixteenths): no alternation");
    }
    {
        SimDisplay display = display_at(144.0, true);
        display.old_path = true;
        display.gpu_ms = 9.0;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(144.0), 0);
        const Run r = run(schedule, 600, kFrequency, steady);
        check(generated_seen(r, r.shown.size() / 2u).most == 0u && display.budget_ms == 0.0,
              "the old path: the GPU governor alone gives the pictures up, dynamic resolution on its own budget");
    }
    {
        SimDisplay display = display_at(144.0, true);
        display.dynres = true;
        display.full_gpu_ms = 26.0;  // 6.5 ms at the floor: 3 x 6.5 is over 15 ms, 2 x 6.5 is not
        display.configured = interpolated_frames_per_game_frame(144.0);
        FrameSchedule schedule(display, kFrequency);
        display.schedule = &schedule;
        schedule.configure(display.configured, 0);
        (void)run(schedule, 900, kFrequency, steady);
        check(display.sixteenths_at_k_fall == display.floor16, "over budget: the resolution at its floor before k falls");
        check(std::min(schedule.gpu_cap(), display.configured) == 1u, "then k falls to what fits at the floor");
    }
}

// Proofs 1 and 4 (P-315): a GPU whose time rises when it idles. A loading screen's low clock reads 14 ms a picture and k
// falls; after it the GPU reads 1.8 times its time while k is lower (its clock fell with its load), which alone would
// keep k down. The arbiter comes back by trying: the trial's own reading, under the load it makes, fits, and k stays.
void test_arbiter_returns_by_trial() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    SimDisplay display = display_at(120.0, true);
    display.full_gpu_ms = 5.0;  // 2 x 5 fits 15 ms; 2 x 9, read while idle, does not
    display.idle_rise = 1.8;
    display.spike_ms = 14.0;
    display.configured = interpolated_frames_per_game_frame(120.0);
    FrameSchedule schedule(display, kFrequency);
    display.schedule = &schedule;
    schedule.configure(display.configured, 0);
    (void)run(schedule, 180, kFrequency, steady);
    check(std::min(schedule.gpu_cap(), display.configured) == 1u, "120 Hz: k = 1 before the loading screen");
    display.spike = true;
    (void)run(schedule, 120, steps_on(180), steady);
    check(std::min(schedule.gpu_cap(), display.configured) == 0u, "the loading screen's reading: k falls");
    display.spike = false;
    check(display.generated_gpu_ms() > 7.5, "idle, the GPU reads a time that does not fit");
    const Run after = run(schedule, 1800, steps_on(300), steady);
    check(std::min(schedule.gpu_cap(), display.configured) == 1u, "k comes back by trial, not by the reading its fall left");
    check(generated_seen(after, after.shown.size() / 2u).least == 1u, "and stays");
}

// Proofs 1 and 5 (P-318, P-019): pictures that cost the render thread more than their slot, and a device near its heat
// limit, lower dynamic resolution's share of the slot; k stays (nothing switches to 60 by itself). A calm, cool device
// lets the share come back by trial. Ten seconds late with nothing left to lower is the missed target the settings say.
// GitHub #154: the last picture held at a level rate while no new one comes. `gaps`: the time from each picture of the
// game's own to the next; returns the times between the presents, the game's and the held ones.
std::vector<double> held_presents(SteadyHold& hold, const std::vector<double>& gaps_ms, bool loading) {
    const std::int64_t tick = kFrequency / 1000;
    std::vector<double> out;
    std::int64_t game = kFrequency;  // the game's next picture
    std::int64_t last = 0;
    const auto present = [&](std::int64_t at) {
        if (last != 0) out.push_back(static_cast<double>(at - last) / static_cast<double>(tick));
        last = at;
    };
    hold.shown(game);
    present(game);
    for (const double gap : gaps_ms) {
        game += static_cast<std::int64_t>(gap * static_cast<double>(tick));
        for (std::int64_t due = hold.due(loading); due != 0 && due < game; due = hold.due(loading)) {
            present(due);
            hold.repeated(loading, due, due);
        }
        present(game);
        hold.shown(game);
    }
    return out;
}

void test_steady_hold() {
    const double step = 1000.0 / 60.0;
    const auto most = [](const std::vector<double>& v) { return *std::max_element(v.begin(), v.end()); };
    const auto least = [](const std::vector<double>& v) { return *std::min_element(v.begin(), v.end()); };
    {
        // Healthy play, and a late picture now and then: nothing is added.
        SteadyHold hold(kFrequency);
        std::vector<double> gaps;
        for (int i = 0; i < 600; ++i) gaps.push_back(i % 50 == 49 ? 60.0 : i % 2 == 0 ? step - 1.0 : step + 1.0);
        const std::vector<double> out = held_presents(hold, gaps, false);
        check(out.size() == gaps.size(), "play: no picture is presented again, late ones too");
        SteadyHold loads(kFrequency);
        gaps.assign(600, step);
        for (std::size_t i = 0; i < gaps.size(); i += 2) gaps[i] += 3.0, gaps[i + 1] -= 3.0;
        check(held_presents(loads, gaps, true).size() == gaps.size(), "a load with its pictures on time: none added");
    }
    {
        // A load that stops the pictures for half a second and more, three times.
        SteadyHold hold(kFrequency);
        std::vector<double> gaps(60, step);
        for (const double stall : {500.0, 120.0, 1400.0}) {
            gaps.push_back(stall);
            gaps.insert(gaps.end(), 30, step);
        }
        const std::vector<double> out = held_presents(hold, gaps, true);
        check(most(out) <= 2.25 * step + 0.1, "a load: no two presents further apart than two pictures and a quarter");
        check(out.size() > gaps.size() + 100, "a load: the last picture is presented again through it");
        check(!hold.holding(), "the game's picture ends the hold");
        std::size_t level = 0;
        for (const double gap : out) level += std::abs(gap - step) < 0.1 ? 1u : 0u;
        check(level * 100 >= out.size() * 95, "a load: the presents keep the pictures' own rate");
    }
    {
        // In play only a stall of a tenth of a second is filled, at the pictures' rate from there.
        SteadyHold hold(kFrequency);
        std::vector<double> gaps(60, step);
        gaps.push_back(400.0);
        gaps.insert(gaps.end(), 10, step);
        const std::vector<double> out = held_presents(hold, gaps, false);
        check(most(out) <= 100.1, "play: a stall is filled after a tenth of a second");
        check(out.size() > gaps.size() + 10, "play: and stays filled until the next picture");
    }
    {
        // A game that stops in play (paused behind another program) is held five seconds; a load as long as it takes.
        SteadyHold paused(kFrequency);
        const std::vector<double> gaps{step, step, 20000.0, step};
        const std::size_t play = held_presents(paused, gaps, false).size() - gaps.size();
        check(play >= 290u && play <= 305u, "play: a stopped game is held for five seconds, then left");
        SteadyHold load(kFrequency);
        check(held_presents(load, gaps, true).size() - gaps.size() > 1100u, "a load of 20 s is held throughout");
    }
    {
        // Pictures at 30 a second (a movie's) and at 240: the hold takes their rate and adds nothing between them.
        SteadyHold movie(kFrequency);
        const std::vector<double> at30(300, 1000.0 / 30.0);
        check(held_presents(movie, at30, true).size() == at30.size(), "30 pictures a second in a load: none added");
        SteadyHold fast(kFrequency);
        fast.set_least(kFrequency / 240);
        std::vector<double> at240(600, 1000.0 / 240.0);
        at240.push_back(300.0);
        const std::vector<double> out = held_presents(fast, at240, true);
        check(out.size() > at240.size() + 60 && most(out) <= 2.25 * 1000.0 / 240.0 + 0.1 && least(out) > 0.0,
              "240 pictures a second: held at 240");
    }
    {
        // Pictures bunched after stalls (the steps catching up) do not raise the held rate past the settings'.
        SteadyHold hold(kFrequency);
        std::vector<double> gaps;
        for (int i = 0; i < 40; ++i) gaps.insert(gaps.end(), {200.0, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5});
        const std::vector<double> out = held_presents(hold, gaps, true);
        const std::size_t added = out.size() - gaps.size();
        check(added <= 40u * static_cast<std::size_t>(200.0 / step), "bunched pictures: held at the settings' rate, no faster");
        check(added >= 40u * 9u, "bunched pictures: the stalls are still filled");
    }
    {
        // A present that was not made (covered window, the pipelines' gate) moves the next one on: no spinning.
        SteadyHold hold(kFrequency);
        hold.shown(kFrequency);
        const std::int64_t due = hold.due(true);
        hold.repeated(true, due, kFrequency);
        check(hold.due(true) >= due + kFrequency / 1000, "a present not made: the next one is a picture later");
        hold.leave();
        check(hold.due(true) == 0, "left: nothing is due");
        hold.shown(kFrequency);
        check(hold.due(true) == 0, "the same present seen again is not a new picture");
    }
}

void test_arbiter_pressure() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    SimDisplay display = display_at(120.0, true);
    display.gpu_ms = 1.0;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
    const std::int64_t slow = kFrequency * 9 / 1000;  // 9 ms a generated picture against an 8.3 ms slot
    int steps = 300;
    const Run late = run(schedule, steps, kFrequency, steady, slow);
    check(schedule.resolution_pressure() < 1.0 && display.budget_ms < 1000.0 / 120.0 - 1e-3,
          "pictures over their slot: the resolution's budget falls");
    check(generated_seen(late, 0u).least == 1u, "k stays: no switch to 60");
    check(!schedule.target_missed(), "five seconds late is not yet a missed target");
    (void)run(schedule, 600, steps_on(steps), steady, slow);
    steps += 600;
    check(schedule.target_missed(), "fifteen seconds late with nothing to lower: the target is missed");
    (void)run(schedule, 2400, steps_on(steps), steady);
    steps += 2400;
    check(!schedule.target_missed() && schedule.resolution_pressure() == 1.0,
          "calm again: the share comes back by trial and the target holds");
    display.headroom = 0.95;
    (void)run(schedule, 300, steps_on(steps), steady);
    steps += 300;
    check(schedule.resolution_pressure() < 1.0, "near the heat limit: the resolution's budget falls");
    check(std::min(schedule.gpu_cap(), 1u) == 1u && !schedule.target_missed(), "heat acts by resolution, not by k");
    display.headroom = 0.5;
    (void)run(schedule, 3000, steps_on(steps), steady);
    check(schedule.resolution_pressure() == 1.0, "cool again: the share comes back");
}

// Pictures alone (no in-between pictures: a limit of 60 or 30) on a renderer that cannot say a present was late (Direct3D), `seconds` of
// them `apart_ms` one after another at the present rate `rate`: `own_ms` the render thread's own work a picture, `game_ms` its wait for the
// game's next list, `gpu_ms` the GPU's time, which the detail governor and dynamic resolution read against the arbiter's budget.
struct Alone {
    double pressure = 0.0;
    double budget_ms = 0.0;
    unsigned detail = 0u;  // far scenery's level
    unsigned sixteenths = 0u;
    bool missed = false;
};
Alone play_alone(double rate, double apart_ms, double own_ms, double game_ms, double gpu_ms, double seconds, bool dynres = true,
                 int hitch_every = 0, double hitch_ms = 0.0) {
    SimDisplay display = display_at(60.0, true);
    display.rate = rate;
    display.dynres = dynres;
    display.full_gpu_ms = gpu_ms;
    FrameSchedule schedule(display, kFrequency);
    display.schedule = &schedule;
    schedule.configure(0u, 0);
    DetailGovernor detail;
    const auto ticks = [](double ms) { return static_cast<std::int64_t>(std::llround(ms * static_cast<double>(kFrequency) / 1000.0)); };
    std::int64_t now = kFrequency;
    std::uint64_t waited = 0u;
    const int pictures = static_cast<int>(seconds * 1000.0 / apart_ms);
    for (int i = 0; i < pictures; ++i) {
        const double apart = hitch_every != 0 && i % hitch_every == hitch_every - 1 ? hitch_ms : apart_ms;
        now += ticks(apart);
        waited += static_cast<std::uint64_t>(ticks(game_ms));
        schedule.frame_alone(now, static_cast<std::uint64_t>(ticks(own_ms)), waited, rate);
        (void)detail.update(gpu_ms, display.budget_ms, apart, display.governor.sixteenths() == 16u);
    }
    return {schedule.resolution_pressure(), display.budget_ms, detail.level(), display.governor.sixteenths(), schedule.target_missed()};
}

void test_arbiter_pictures_alone() {
    // The owner's play: 60, the GPU 14.2 ms, the render thread 2.2 ms and its wait for the display the rest of the slot.
    const Alone at60 = play_alone(60.0, 1000.0 / 60.0, 2.2, 1.0, 14.2, 20.0);
    check(at60.pressure == 1.0 && std::abs(at60.budget_ms - 1000.0 / 60.0) < 1e-9, "60, every picture in its slot: the budget is the slot");
    check(at60.detail == 0u && at60.sixteenths == 16u, "60, 14.2 ms of GPU time: far scenery and the resolution stay whole");
    check(!at60.missed, "60, every picture in its slot: no missed target");
    // At 30 a picture has 33 ms, on the render thread too.
    const Alone at30 = play_alone(30.0, 1000.0 / 30.0, 2.2, 15.0, 28.5, 20.0);
    check(at30.pressure == 1.0 && std::abs(at30.budget_ms - 1000.0 / 30.0) < 1e-9, "30, every picture in its slot: the budget is 33 ms");
    check(at30.detail == 0u && at30.sixteenths == 16u && !at30.missed, "30: far scenery and the resolution whole, no missed target");
    const Alone slow30 = play_alone(30.0, 1000.0 / 30.0, 20.0, 2.0, 10.0, 20.0);
    check(slow30.pressure == 1.0 && !slow30.missed, "30, the render thread 20 ms a picture: in its slot, not past a step's 17 ms");
    // Pictures that are late: 55 a second at 60, and one in five a refresh late.
    const Alone behind = play_alone(60.0, 18.2, 2.2, 0.0, 14.0, 20.0, false);
    check(behind.pressure < 1.0 && behind.budget_ms < 16.0, "60, a picture every 18.2 ms: late, the budget falls");
    check(behind.missed, "60, twenty seconds late with nothing to lower: the target is missed");
    check(play_alone(60.0, 1000.0 / 60.0, 2.2, 0.0, 14.0, 1.0, false, 5, 2000.0 / 60.0).pressure < 1.0, "60, one picture in five a refresh late: late");
    check(play_alone(60.0, 1000.0 / 60.0, 13.5, 0.0, 8.0, 1.0).pressure < 1.0, "60, the render thread's own work past 12.5 ms: near its slot");
    // Not late: a game that is itself slow, and a hitch now and then.
    check(play_alone(60.0, 20.0, 2.2, 6.0, 10.0, 20.0).pressure == 1.0, "60, a game of 50 steps a second: no picture of the renderer's is late");
    check(play_alone(60.0, 1000.0 / 60.0, 2.2, 1.0, 10.0, 20.0, true, 120, 70.0).pressure == 1.0, "60, a hitch every two seconds: no load");
}

// The render thread's own work (display_wait.h): a wait for the display, held in a DisplayWait, is none of it.
// Row 864: a black picture drawn inside a frame is handed to the display at that frame's end (read from the render
// core's source: its renderers need a GPU).
void test_black_pictures_are_presented() {
#ifdef GALAXY_RENDER_SOURCES
    std::ifstream file(std::string(GALAXY_RENDER_SOURCES) + "render_core.cpp", std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    check(text.find("black_drawn = present_black_picture(true);") != std::string::npos &&
              text.find("present_swap_chain || black_drawn,") != std::string::npos,
          "a black picture drawn in a frame is presented at its end");
#endif
}

void test_own_work() {
    const auto ms = [](std::uint64_t ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(galaxy::qpc_frequency()); };
    const auto busy = [](double for_ms) {
        const std::int64_t until = galaxy::qpc_now() + static_cast<std::int64_t>(for_ms * static_cast<double>(galaxy::qpc_frequency()) / 1000.0);
        while (galaxy::qpc_now() < until) {
        }
    };
    const std::int64_t from = galaxy::qpc_now();
    const OwnWork work;
    busy(3.0);
    {
        const DisplayWait waits;
        busy(30.0);
    }
    const std::int64_t now = galaxy::qpc_now();
    const double whole = ms(static_cast<std::uint64_t>(now - from));
    const double own = ms(work.spent(now));
    check(own >= 2.9 && own <= whole - 29.9, "the wait for the display is no work of the thread's");
    // The same wait by its moments: the part of it inside a step, for a step begun before, in or after it.
    const std::int64_t held_ms = galaxy::qpc_frequency() * 30 / 1000;
    check(t_display_waits.within(from, now) >= held_ms && t_display_waits.within(from, now) <= now - from, "a step holds its waits");
    check(t_display_waits.within(now, now + held_ms) == 0, "a wait before a step is none of its");
    DisplayWaits kept;
    kept.add(100, 200);
    kept.add(300, 350);
    kept.add(400, 400);
    check(kept.within(0, 1000) == 150 && kept.within(150, 320) == 70 && kept.within(200, 300) == 0 && kept.within(120, 130) == 10,
          "a wait counts for the part of it inside the step");
    for (std::int64_t i = 0; i < 100; ++i) kept.add(1000 + 10 * i, 1005 + 10 * i);
    check(kept.within(1000 + 10 * 68, 2000) == 32 * 5 && kept.within(0, 1000) == 0, "the last waits are kept, the oldest written over");
#ifdef GALAXY_RENDER_SOURCES
    // Every renderer holds its waits for the display in one: the pacer's sleep, the next image and the present.
    const auto text_of = [](const char* name) {
        std::ifstream file(std::string(GALAXY_RENDER_SOURCES) + name, std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        return text;
    };
    const auto held = [&](const char* name, const char* part, int times) {
        const std::string text = text_of(name);
        const std::string span = std::string("RenderPart::") + part + ");\n";
        int found = 0, waits = 0;
        for (std::size_t at = text.find(span); at != std::string::npos; at = text.find(span, at + 1u)) {
            ++found;
            const std::size_t next = text.find_first_not_of(' ', at + span.size());
            waits += text.compare(next, 24u, "const DisplayWait waits;") == 0 ? 1 : 0;
        }
        if (found != times || waits != times) {
            std::printf("%s %s: %d waits, %d held\n", name, part, found, waits);
        }
        return found == times && waits == times;
    };
    check(held("renderer_common.cpp", "PacingSleep", 1), "the pacer's sleep is a wait for the display");
    // Reflex, Anti-Lag 2 and XeLL sleep at one place of each renderer that has them.
    const auto wrapped = [&](const char* name, const char* call) {
        const std::string text = text_of(name);
        const std::size_t at = text.find(call);
        return at != std::string::npos && text.find(call, at + 1u) == std::string::npos &&
               text.substr(0u, at).ends_with("const DisplayWait waits;\n            ");
    };
    check(wrapped("renderer_d3d12.cpp", "streamline::reflex_sleep();"), "Direct3D 12's low latency sleep is a wait for the display");
    check(wrapped("vk/renderer_vk.cpp", "vk::streamline_vk::open_frame("), "Vulkan's");
    // A step's work goes to the frame phase by one door, which takes those waits out, on every renderer.
    const std::string steps = text_of("render_core.cpp");
    check(steps.find("g_step_work.record(") == steps.rfind("g_step_work.record(") &&
              steps.find("done_qpc - t_display_waits.within(step_qpc, done_qpc)") != std::string::npos,
          "a step's work holds no wait for the display");
    check(held("renderer_d3d12.cpp", "Acquire", 1) && held("renderer_d3d12.cpp", "Present", 1), "Direct3D 12's waits for the display");
    check(held("d3d11/renderer_d3d11.cpp", "Acquire", 1) && held("d3d11/renderer_d3d11.cpp", "Present", 1), "Direct3D 11's");
    check(held("vk/renderer_vk.cpp", "Acquire", 1) && held("vk/renderer_vk.cpp", "Present", 1), "Vulkan's");
    check(held("mtl/renderer_mtl.mm", "Acquire", 2), "Metal's");
    const std::string core = text_of("render_core.cpp");
    check(core.find("schedule_.frame_alone(now, work.spent(now), game_waited_ticks_,") != std::string::npos &&
              core.find("const std::uint64_t spent = work.spent(galaxy::qpc_now());") != std::string::npos,
          "the render core gives the schedule the thread's own work");
#endif
}

// G10.6's proof 1: a ramp of the render thread's time a picture at 120 Hz (an 8.33 ms slot), half a millisecond more
// each second from 4 ms. A picture is late once its time passes the slot (8.5 ms on). The arbiter's first step down of
// the resolution comes from the ready times past three quarters of the slot (6.5 ms), before the first late picture; it
// returns by trial once the ramp is gone. The same ramp with the arbiter of lates alone (--diagnostics arbiter-late) steps
// down only at the first late picture: it fails the proof.
struct RampResult {
    double fell_at_ms = 0.0;  // the ramp's time a picture when the resolution's share first fell (0: never)
    FrameSchedule::Acted first = FrameSchedule::Acted::None;
    double back = 0.0;        // the share after the ramp
};

RampResult ramp(bool late_path) {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    SimDisplay display = display_at(120.0, true);
    display.gpu_ms = 1.0;
    display.late_path = late_path;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
    RampResult result;
    int steps = 0;
    (void)run(schedule, 120, kFrequency, steady, kFrequency * 4 / 1000);
    steps += 120;
    for (double ms = 4.0; ms <= 10.0 + 1e-9; ms += 0.5) {
        (void)run(schedule, 60, steps_on(steps), steady, static_cast<std::int64_t>(ms * static_cast<double>(kFrequency) / 1000.0));
        steps += 60;
        if (result.fell_at_ms == 0.0 && schedule.resolution_pressure() < 1.0) {
            result.fell_at_ms = ms;
            result.first = schedule.first_acted();
        }
    }
    (void)run(schedule, 3600, steps_on(steps), steady, kFrequency * 4 / 1000);
    result.back = schedule.resolution_pressure();
    return result;
}

void test_arbiter_before_a_miss() {
    const double slot_ms = 1000.0 / 120.0;
    const double first_late_ms = 8.5;  // the ramp's first time over the slot
    const RampResult early = ramp(false);
    check(early.fell_at_ms > 0.0 && early.fell_at_ms < first_late_ms && early.fell_at_ms > 0.75 * slot_ms - 0.5,
          "the ramp: the resolution steps down at the ready times past three quarters of the slot, before the first late picture");
    check(early.first == FrameSchedule::Acted::Tight, "and the input that acted is the ready times");
    check(early.back == 1.0, "the ramp gone: the share comes back by trial");
    const RampResult late = ramp(true);
    check(late.fell_at_ms >= first_late_ms && late.first == FrameSchedule::Acted::Late,
          "the arbiter of lates alone steps down only at the first late picture (the old arbiter fails the proof)");
}

// G10.6's proof 3: a device warming from 0.72 with the forecast ten seconds on at 0.80 lowers the resolution before the
// headroom reaches 0.9, and says the forecast acted; the arbiter of lates alone waits for 0.9. Below the device's light
// threshold (0.75 here) the same forecast acts on nothing; a forecast that is not rising acts on nothing.
void test_arbiter_warming() {
    const std::vector<std::int64_t> steady{kFrequency / 500};
    const auto warmed = [&](double headroom, double ahead, double light, bool late_path) {
        SimDisplay display = display_at(120.0, true);
        display.gpu_ms = 1.0;
        display.headroom = headroom;
        display.ahead = ahead;
        display.light = light;
        display.late_path = late_path;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
        (void)run(schedule, 300, kFrequency, steady);
        return std::make_pair(schedule.resolution_pressure(), schedule.first_acted());
    };
    const auto rising = warmed(0.72, 0.80, 0.0, false);
    check(rising.first < 1.0 && rising.second == FrameSchedule::Acted::Warming,
          "headroom 0.72 and climbing (0.80 ten seconds on): the resolution falls before 0.9, by the forecast");
    check(warmed(0.72, 0.80, 0.0, true).first == 1.0, "the arbiter of lates alone: nothing until 0.9");
    check(warmed(0.72, 0.80, 0.75, false).first == 1.0, "below the device's light threshold the forecast acts on nothing");
    check(warmed(0.72, 0.72, 0.0, false).first == 1.0 && warmed(0.85, 0.80, 0.0, false).first == 1.0,
          "a forecast that is not rising acts on nothing");
    check(warmed(0.95, 0.95, 0.0, true).first < 1.0, "0.9 and above: both arbiters lower the resolution");
}

// G10.9's proof 1 (the test half) and proof 5: the ceiling for each game mode; a run in battery gives dynamic resolution
// its ceiling once, a return to standard takes it away; the planted battery-ignored build reads the mode and gives none,
// so it fails the battery case. With the governor, a ceiling holds the share under it however light the GPU's time.
void test_game_mode_ceiling() {
    check(FrameSchedule::resolution_ceiling(FrameSchedule::kGameModeBattery, false) == FrameSchedule::kBatteryCeiling &&
              FrameSchedule::kBatteryCeiling < 16u,
          "battery: a lower ceiling");
    bool whole = true;
    for (const int mode : {-1, 0, 1, 2, 4}) {
        whole &= FrameSchedule::resolution_ceiling(mode, false) == 16u;
    }
    check(whole, "standard, performance, custom, unsupported and not known: the whole render size");
    check(FrameSchedule::resolution_ceiling(FrameSchedule::kGameModeBattery, true) == 16u,
          "the planted fault ignores battery (and the battery case refuses it)");
    const std::vector<std::int64_t> steady{kFrequency / 500};
    for (const bool planted : {false, true}) {
        SimDisplay display = display_at(120.0, true);
        display.gpu_ms = 1.0;
        display.mode = FrameSchedule::kGameModeBattery;
        display.ignore_battery = planted;
        FrameSchedule schedule(display, kFrequency);
        schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
        (void)run(schedule, 240, kFrequency, steady);
        const bool battery_held = display.ceiling == FrameSchedule::kBatteryCeiling && display.ceilings == 1u;
        check(planted ? !battery_held : battery_held,
              planted ? "battery-ignored gives no ceiling in battery mode" : "battery mode gives the ceiling once");
        display.mode = 1;
        (void)run(schedule, 240, steps_on(240), steady);
        check(display.ceiling == 16u && schedule.ceiling() == 16u, "back to standard: the whole render size again");
    }
    ResolutionGovernor governor;
    governor.set_floor(8u);
    governor.set_ceiling(FrameSchedule::kBatteryCeiling);
    for (unsigned f = 0; f < 4000u; ++f) {
        (void)governor.update(0.5, 16.6, 4.0);  // a light GPU: room for the whole size
    }
    check(governor.sixteenths() == FrameSchedule::kBatteryCeiling, "a light GPU stays at the ceiling, not above it");
    governor.set_ceiling(16u);
    for (unsigned f = 0; f < 4000u; ++f) {
        (void)governor.update(0.5, 16.6, 4.0);
    }
    check(governor.sixteenths() == 16u, "the ceiling gone: the share climbs back to the whole");
    governor.set_floor(14u);
    governor.set_ceiling(10u);
    check(governor.sixteenths() == 14u && governor.ceiling_sixteenths() == 14u, "a ceiling under the floor: the floor holds");
}

// Proof 3 (P-316): with no in-between pictures left on a 120 Hz display, the 60 frames a second keep every second
// refresh, one of the two, whatever their lists' lateness, between the arbiter's trials of a higher k: a slot pulled to
// the moment the list came leaves the vblanks, and the next sequence's nearest vblank can be the other one.
void test_capped_frames_keep_their_refresh() {
    const std::vector<std::int64_t> jitter{kFrequency / 2000, kFrequency / 250, kFrequency / 1000, kFrequency / 160,
                                           kFrequency / 400};
    SimDisplay display = display_at(120.0, true);
    display.gpu_ms = 20.0;  // nothing fits: k = 0
    display.temporal = true;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(120.0), 0);
    const Run r = run(schedule, 1800, kFrequency, jitter);
    std::size_t frames = 0;
    std::size_t off_vblank = 0;
    std::size_t phase_changes = 0;
    std::int64_t phase = -1;
    for (std::size_t i = r.shown.size() / 4u; i < r.shown.size(); ++i) {
        const Shown& s = r.shown[i];
        if (s.generated != 0u) {
            phase = -1;  // a trial of a higher k: its own clock
            continue;
        }
        const std::int64_t from = s.picture.slot - display.vblank0;
        if (from % display.period != 0) {
            ++off_vblank;
            continue;
        }
        const std::int64_t at = (from / display.period) % 2;
        if (phase >= 0 && at != phase) ++phase_changes;
        phase = at;
        ++frames;
    }
    char what[200];
    std::snprintf(what, sizeof what,
                  "capped frames keep every second refresh, the same one: %zu frames, %zu off the vblanks, %zu changes "
                  "of the refresh",
                  frames, off_vblank, phase_changes);
    check(frames > 800u && off_vblank == 0u && phase_changes == 0u, what);
    check(display.suspended > 0u, "none fits: the generated pictures' temporal upscaling suspended");
}

// The render thread on a GPU that needs about a whole game step a frame: a frame's walk holds the thread for the GPU's
// time whether it is shown or not, the game goes on beside it, up to two lists queued (render_queue_depth), and a list is
// taken before a slot not yet due (RenderCore::render_loop, start_interp_sequence).
struct Saturated {
    double shown_hz = 0.0;
    double made_hz = 0.0;
    double longest_ms = 0.0;  // the longest time from a picture shown to the next
    std::uint64_t unseen = 0;
};

Saturated run_saturated(SimDisplay& display, double gpu_from_ms, double gpu_to_ms, SimSwapChain* chain) {
    constexpr std::int64_t kSeconds = 20;
    constexpr std::size_t kQueued = 2u;
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(display.rate), 0);
    std::mt19937 random{20261228u};
    std::uniform_real_distribution<double> gpu(gpu_from_ms, gpu_to_ms);
    struct List {
        std::int64_t step = 0;
        std::int64_t arrived = 0;
    };
    std::vector<List> queue;
    const std::int64_t begin = kFrequency;
    const std::int64_t from = begin + 2 * kFrequency;  // counted once it runs evenly
    const std::int64_t end = begin + kSeconds * kFrequency;
    std::int64_t now = begin;
    std::int64_t step = begin;                    // the game's step under way
    std::int64_t ready = step + kFrequency / 250;  // and its list
    std::int64_t last = 0;
    std::uint64_t shown = 0, made = 0;
    Saturated result;
    const auto game = [&] {
        while (ready <= now && queue.size() < kQueued) {
            queue.push_back({step, ready});
            step = std::max(step + static_cast<std::int64_t>(kStep), ready);
            ready = step + kFrequency / 250;
        }
        // Held back by a full queue: its list is handed over when there is room.
        if (queue.size() >= kQueued) ready = std::max(ready, now);
    };
    const auto walk = [&] {
        now += static_cast<std::int64_t>(gpu(random) * 1e-3 * static_cast<double>(kFrequency));
        if (now >= from) ++made;
    };
    const auto show = [&](const SchedulePicture& picture) {
        walk();
        std::int64_t moment = now;
        if (chain != nullptr) {
            now = std::max(now, chain->present(picture.slot, now));
            moment = chain->last_shown;
        }
        if (picture.kind == SchedulePicture::Kind::Generated) {
            schedule.generated_drawn(static_cast<std::uint64_t>(kFrequency / 1000), true);
        }
        if (now < from) return;
        ++shown;
        if (last != 0) result.longest_ms = std::max(result.longest_ms, static_cast<double>(moment - last) * 1e3 / kFrequency);
        last = moment;
    };
    const auto replace = [&] {
        if (schedule.supersede()) {
            ++result.unseen;
            walk();
        }
        schedule.begin_waiting(now);
    };
    const auto advance = [&] {
        SchedulePicture picture = schedule.next(now, false);
        if (picture.kind == SchedulePicture::Kind::Begin) {
            replace();
            picture = schedule.next(now, false);
        }
        if (picture.kind == SchedulePicture::Kind::Generated || picture.kind == SchedulePicture::Kind::Frame) show(picture);
    };
    while (now < end) {
        display.now = now;
        game();
        const bool due = schedule.busy() && schedule.slot_due() <= now;
        const bool frame_only = schedule.sequence().active && schedule.sequence().next != 0u && schedule.slot_t() >= 1.0 - 1e-3;
        if (schedule.busy() && (queue.empty() || (due && !frame_only))) {
            const std::int64_t before = now;
            if (!due) now = std::min(schedule.slot_due(), std::max(now + 1, ready));
            if (schedule.slot_due() <= now) advance();
            if (now == before) now += kFrequency / 20000;
            continue;
        }
        if (queue.empty()) {
            now = std::max(now + 1, ready);
            continue;
        }
        const List list = queue.front();
        queue.erase(queue.begin());
        if (schedule.waiting()) {
            if (const SchedulePicture unseen = schedule.show_unseen(now); unseen.kind != SchedulePicture::Kind::None) show(unseen);
            replace();
        }
        schedule.start(now, list.arrived, list.step, false);
        schedule.note_step(list.arrived, 0u);
        advance();
    }
    const double seconds = static_cast<double>(end - from) / static_cast<double>(kFrequency);
    result.shown_hz = static_cast<double>(shown) / seconds;
    result.made_hz = static_cast<double>(made) / seconds;
    return result;
}

// A player's Mali-G52 at 120 Hz with FIFO presents, 16.8 ms a frame: no in-between picture fits, and the schedule showed
// 10 of the 54 frames a second the GPU made. Every frame made is shown, with or without the display's answers.
void test_slow_gpu_shows_what_it_makes() {
    for (const double refresh : {120.0, 90.0, 144.0, 60.0}) {
        for (const double middle : {15.5, 16.8, 18.0, 25.0}) {
            for (int kind = 0; kind < 4; ++kind) {
                SimDisplay display = display_at(refresh, true);
                display.gpu_ms = middle;
                SimSwapChain chain{display};
                chain.asks = kind == 2;
                chain.held = kind == 3 ? 5 : 0;
                if (kind != 0) {
                    display.model = &chain.model;
                    display.queue = kind == 1 ? 1u : 0u;
                }
                const Saturated r = run_saturated(display, middle - 1.0, middle + 1.0, kind != 0 ? &chain : nullptr);
                const double most = std::min(kGameStepRate, 1000.0 / middle);
                char what[200];
                std::snprintf(what, sizeof what,
                              "a slow GPU's frames are shown: %.0f Hz, %.1f ms, display %d: %.1f shown and %.1f made a second, "
                              "%llu unseen, at most %.0f ms apart",
                              refresh, middle, kind, r.shown_hz, r.made_hz, static_cast<unsigned long long>(r.unseen),
                              r.longest_ms);
                check(r.shown_hz > 0.92 * most && r.longest_ms < 4.0 * 1000.0 / most, what);
            }
        }
    }
}

// 2D (low-end GPUs): held at 95 % to 150 % of its budget, the scene's GPU time moves the detail and then the resolution
// down and they settle; they never hunt (a level or a step back up and down again) while the load stays. Near a level's
// 90 % line the noise may take one more level down late (three pictures over it in a row), never one back up. The two are
// driven as DynamicResolution::choose drives them: the detail first, with room to rise only at the resolution's ceiling,
// the resolution only once the detail is at its last level. The scene's cost: a fixed quarter and three quarters that
// scale with the step's pixels, each detail level a further 6 % less; every picture's time off by up to 5 % either way.
void test_governors_sustained_load() {
    constexpr double kBudget = 1000.0 / 60.0;
    for (const double load : {0.95, 1.0, 1.05, 1.2, 1.5}) {
        DetailGovernor detail;
        ResolutionGovernor resolution;
        std::uint32_t noise = 0x2545f491u;
        int last_direction = 0;  // +1 the picture got cheaper (down a level or step), -1 dearer
        unsigned reversals = 0u, changes = 0u, last_change = 0u;
        unsigned level = 0u, step = 0u;
        constexpr unsigned kPictures = 60u * 600u;      // ten minutes at 60 a second
        constexpr unsigned kSettledBy = kPictures / 2u;  // no change in the last five minutes
        for (unsigned f = 0u; f < kPictures; ++f) {
            noise = noise * 1664525u + 1013904223u;
            const double jitter = 0.95 + 0.10 * static_cast<double>(noise >> 8) / 16777216.0;
            const double side = static_cast<double>(resolution.sixteenths()) / 16.0;
            const double cost = (0.25 + 0.75 * side * side) * (1.0 - 0.06 * static_cast<double>(level));
            const double gpu_ms = load * kBudget * cost * jitter;
            const bool at_ceiling = resolution.step() == resolution.highest_step();
            const unsigned new_level = detail.update(gpu_ms, kBudget, kBudget, at_ceiling);
            if (detail.lowest()) {
                (void)resolution.update(gpu_ms, kBudget, kBudget);
            }
            const unsigned new_step = resolution.step();
            const int direction = new_level > level || new_step > step ? 1 : (new_level < level || new_step < step ? -1 : 0);
            if (direction != 0) {
                ++changes;
                last_change = f;
                reversals += last_direction != 0 && direction != last_direction ? 1u : 0u;
                last_direction = direction;
            }
            level = new_level;
            step = new_step;
        }
        char what[192];
        std::snprintf(what, sizeof(what),
                      "governors at %.0f %% of the budget: %u changes, the last at %.1f s, %u reversals (level %u, %u/16)",
                      load * 100.0, changes, static_cast<double>(last_change) / 60.0, reversals, level, resolution.sixteenths());
        check(reversals == 0u && changes > 0u && last_change < kSettledBy, what);
    }
}

// The detail Nebula adds past the console's picture (detail_governor.h): spent a level at a time while the GPU's time stays
// over its budget, down to the last level and no further; back a level at a time once the time, with what the level
// above was measured to cost, leaves room, and only where the resolution is whole.
void test_detail_governor() {
    constexpr double kBudget = 16.6, kPicture = 16.6;
    const auto run = [](DetailGovernor& governor, unsigned pictures, double gpu_ms, bool may_rise) {
        for (unsigned f = 0; f < pictures; ++f) {
            (void)governor.update(gpu_ms, kBudget, kPicture, may_rise);
        }
        return governor.level();
    };
    DetailGovernor governor;
    check(run(governor, 2000u, 9.0, true) == 0u, "detail: a GPU within its budget keeps every level's detail");
    (void)run(governor, 20u, 9.0, true);
    (void)governor.update(20.0, kBudget, kPicture, true);
    (void)governor.update(20.0, kBudget, kPicture, true);
    check(run(governor, 200u, 9.0, true) == 0u, "detail: two slow pictures are no trend");
    check(run(governor, 4u, 20.0, true) == 1u, "detail: over 90 % for 3 pictures and 50 ms: one level down");
    check(run(governor, 12u, 20.0, true) == 1u, "detail: a level waits for its measurement before the next");
    check(run(governor, 2000u, 20.0, true) == kDetailLevelCount - 1u && governor.lowest(),
          "detail: held over budget, down to the last level");
    check(run(governor, 2000u, 30.0, true) == kDetailLevelCount - 1u, "detail: never past the last level");
    check(run(governor, 2000u, 4.0, false) == kDetailLevelCount - 1u, "detail: no level back while the resolution is not whole");
    const unsigned rose = run(governor, 2000u, 4.0, true);
    check(rose == 0u, "detail: room for long enough, back level by level to all of it");

    // A level whose measured cost leaves no room stays left out: down from 11 ms to 6 ms the first level cost 5.
    DetailGovernor measured;
    (void)run(measured, 40u, 11.0, true);
    (void)run(measured, 4u, 16.0, true);  // over: down a level, the level before measured at 16 ms
    check(measured.level() == 1u, "detail: one level down");
    check(run(measured, 750u, 9.0, true) == 1u, "detail: 9 ms with the level's 7 ms back is over 75 %: it stays out");
    check(run(measured, 50u, 3.0, true) == 1u, "detail: less than a second of 3 ms is no room yet");
    check(run(measured, 100u, 3.0, true) == 0u, "detail: 3 ms with its 7 ms back fits: the level returns");
    // For twelve seconds of calm, that is: past twenty its cost is doubted and the level tried.
    DetailGovernor doubted;
    (void)run(doubted, 40u, 11.0, true);
    (void)run(doubted, 4u, 16.0, true);
    check(run(doubted, 1300u, 9.0, true) == 0u, "detail: after 20 s with room but for the level's 7 ms it is tried");

    DetailGovernor reset;
    (void)run(reset, 2000u, 20.0, true);
    reset.reset();
    check(reset.level() == 0u, "detail: a reset draws all of it again");

    // G10.15: what a level leaves out fades over a band of sizes and eases over a time between levels.
    constexpr unsigned kLast = kDetailLevelCount - 1u;
    constexpr float kUnmeasured = std::numeric_limits<float>::infinity();
    check(detail_share(kDetailFarPixels, 0.01f, 0u) == 1.0f && detail_share(kDetailRefinePixels, 0.0f, 0u) == 1.0f,
          "fade: level 0 draws every far object and refines every curve");
    // However busy the GPU, nothing larger than 16 pixels goes: 2.0.0's last level left all far scenery out, and a slow GPU
    // showed a world that ended at 100 metres.
    bool stays = true;
    for (unsigned level = 0u; level < kDetailLevelCount; ++level) {
        for (float span = 16.05f; span < 4000.0f; span *= 1.05f) {
            stays = stays && detail_fade(detail_share(kDetailFarPixels, span, level)) > 0u &&
                    detail_fade(eased_detail_share(kDetailFarPixels, span, static_cast<float>(level) + 0.5f)) > 0u;
        }
        stays = stays && detail_fade(detail_share(kDetailFarPixels, 32.0f, level)) == kFadeSteps;
    }
    check(stays, "far scenery: at the last level a thing of more than 16 pixels is still drawn, one of 32 whole");
    check(detail_share(kDetailFarPixels, 1.0e6f, kLast) == 1.0f && detail_share(kDetailFarPixels, kUnmeasured, kLast) == 1.0f &&
              detail_share(kDetailFarPixels, 15.0f, kLast) == 0.0f,
          "fade: the last level leaves out only what is small");
    // Audit 02 2.7: no level drops a curved surface's refined triangles (detail_governor.h detail_keeps_shape): the tracer
    // and the raster read one mesh, so a coarser one at a low level would put a facet where the other sees a curve.
    bool keeps_shape = true;
    for (unsigned level = 0u; level < kDetailLevelCount; ++level) {
        keeps_shape = keeps_shape && detail_share(kDetailRefinePixels, kUnmeasured, level) == 1.0f &&
                      detail_share(kDetailRefinePixels, 0.0f, level) == 1.0f && detail_share(kDetailRefinePixels, 1.0e6f, level) == 1.0f;
    }
    check(keeps_shape, "fade: every level refines every curve");
    check(detail_share(kDetailFarPixels, kUnmeasured, 1u) == 1.0f && detail_share(kDetailRefinePixels, kUnmeasured, kLast) == 1.0f,
          "fade: what cannot be sized is drawn at every level");
    check(detail_share(kDetailFarPixels, 4.0f, 1u) == 0.0f && detail_share(kDetailFarPixels, 6.0f, 1u) == 0.5f &&
              detail_share(kDetailFarPixels, 8.0f, 1u) == 1.0f && detail_share(kDetailFarPixels, 100.0f, 1u) == 1.0f,
          "fade: a band from the level's pixels to twice them, linear between");
    check(detail_share(kDetailFarPixels, std::numeric_limits<float>::quiet_NaN(), 1u) == 0.0f, "fade: no measure, no share");
    bool continuous = true;  // no step bigger than the size's own change: no pop as an object nears or recedes
    for (unsigned level = 1u; level <= kLast; ++level) {
        float before = detail_share(kDetailFarPixels, 0.0f, level);
        for (float span = 0.05f; span < 200.0f; span += 0.05f) {
            const float share = detail_share(kDetailFarPixels, span, level);
            continuous = continuous && share >= before && share - before <= 0.05f / kDetailFarPixels[level] + 1e-4f;
            before = share;
        }
    }
    check(continuous, "fade: the share grows with the size and never jumps");
    check(eased_detail_share(kDetailFarPixels, 6.0f, 1.5f) == 0.25f && eased_detail_share(kDetailFarPixels, 6.0f, 1.0f) == 0.5f &&
              eased_detail_share(kDetailFarPixels, 6.0f, 2.0f) == 0.0f,
          "fade: between two levels, between their shares");
    check(eased_detail_share(kDetailFarPixels, 16.0f, static_cast<float>(kLast) - 0.25f) == 0.25f &&
              eased_detail_share(kDetailFarPixels, 16.0f, 99.0f) == 0.0f && eased_detail_share(kDetailFarPixels, 1.0f, -3.0f) == 1.0f,
          "fade: into the last level over the time too; outside the levels, the end's");
    check(detail_fade(0.0f) == 0u && detail_fade(1.0f) == kFadeSteps && detail_fade(0.5f) == 8u && detail_fade(2.0f) == kFadeSteps &&
              detail_fade(-1.0f) == 0u && detail_fade(0.001f) == 1u && detail_fade(0.999f) == kFadeSteps - 1u,
          "fade: shares as the draw's pattern step, never all or none between");
    float eased = 0.0f;
    unsigned changes = 0u;
    float last_value = eased;
    for (unsigned frame = 0u; frame < 12u; ++frame) {  // 200 ms at 60 frames a second
        eased = ease_detail_level(eased, 1u, 1000.0 / 60.0);
        changes += eased != last_value ? 1u : 0u;
        last_value = eased;
    }
    check(std::fabs(eased - 1.0f) < 1e-4f && changes == 12u, "fade: a level change eases over 200 ms, a little each picture");
    check(ease_detail_level(3.0f, 1u, 10000.0) == 1.0f && ease_detail_level(1.0f, 1u, 16.0) == 1.0f &&
              ease_detail_level(1.0f, 4u, -5.0) == 1.0f,
          "fade: the ease stops at the level and never runs backwards");
    check(DetailGovernor::kSettleMs >= kDetailFadeMs, "fade: a level holds until its fade has ended");
    // An actor keeps its full model whatever the setting and the level.
    check(!detail_allows_distance_models(true, static_cast<float>(kLast)) && !detail_allows_distance_models(true, 0.0f) &&
              !detail_allows_distance_models(false, static_cast<float>(kLast)),
          "far scenery: no level and no setting shows an actor's distance model");
}

// A load that ends just as a level is measured (a door, a scene's first seconds) is not that level's saving: 2.0.0 took it for
// one, and the far scenery stayed away for as long as the game ran, on a GPU at a tenth of its budget.
void test_far_scenery_comes_back() {
    unsigned stuck = 0u, thinned = 0u;
    for (const double rate : {60.0, 120.0}) {
        const double ms = 1000.0 / rate;
        for (const double after : {0.1, 0.3, 0.5}) {
            for (double load = 50.0; load <= 3000.0; load += 50.0) {
                DetailGovernor governor;
                double seen = after * ms;  // the game's running time: a tenth of the way a picture (FrameGpuTime)
                unsigned most = 0u;
                for (unsigned f = 0u; f < static_cast<unsigned>((load + 60000.0) / ms); ++f) {
                    seen += ((f < static_cast<unsigned>(load / ms) ? 2.0 : after) * ms - seen) / 10.0;
                    most = std::max(most, governor.update(seen, ms, ms, true));
                }
                stuck += governor.level() != 0u ? 1u : 0u;
                thinned += most != 0u ? 1u : 0u;
            }
        }
    }
    char line[160];
    std::snprintf(line, sizeof line, "far scenery: a minute after a load of up to three seconds all of it is back (%u of %u are not)", stuck, thinned);
    check(stuck == 0u && thinned > 300u, line);
    // A level that did save what was measured is tried ever more seldom: at 9 ms of 20, with 8 ms more a level up.
    DetailGovernor governor;
    unsigned changes = 0u, before = 0u;
    for (unsigned f = 0u; f < 60000u; ++f) {  // twenty minutes at 50 a second
        const unsigned level = governor.update(governor.level() == 0u ? 19.0 : 11.0, 20.0, 20.0, true);
        changes += level != before ? 1u : 0u;
        before = level;
    }
    std::snprintf(line, sizeof line, "far scenery: a level that is worth it goes and comes back for a try six times in twenty minutes at most (%u changes)", changes);
    check(changes >= 3u && changes <= 13u, line);
}

// The stipple is spatiotemporal blue noise (core/fade_stencil.h kFadeNoise, materials/fade_pattern.hlsl): the tile's ranks
// are each of 0-255 once; every threshold's pixels (a fade of f steps) spread with no strong frequency (a 4x4 ordered
// pattern puts up to all of a threshold's energy in one frequency, the cross-hatch: 1.0 at half its steps; the tile's
// largest share is under 0.04) and no low-frequency clumps (under half white noise's); the shader holds the same
// numbers; the tile moves each frame, through every place.
void test_fade_noise() {
    using namespace galaxy::render::core;
    constexpr unsigned kPixels = kFadeTile * kFadeTile;
    bool each_once = true;
    unsigned seen[kPixels]{};
    for (unsigned p = 0; p < kPixels; ++p) {
        each_once = each_once && seen[kFadeNoise[p]]++ == 0u;
    }
    check(each_once, "fade noise: the tile's ranks are 0-255, each once");
    // What the stencil holds is fade_step's: the tile read at the frame's shift. Measured at the first frame's place and
    // another frame's, so a step that reads anything but the tile (a 4x4 ordered pattern) is caught.
    bool no_grid = false, tile_read = true;
    double worst_peak = 0.0, worst_low = 0.0;
    for (const unsigned shift : {0u, fade_shift(3u)}) {
        unsigned steps[kPixels]{};
        for (unsigned p = 0; p < kPixels; ++p) {
            const unsigned x = p % kFadeTile, y = p / kFadeTile;
            steps[p] = fade_step(x, y, shift);
            tile_read = tile_read && steps[p] == (unsigned{kFadeNoise[((y + (shift >> 4u)) % kFadeTile) * kFadeTile +
                                                                       (x + (shift & 15u)) % kFadeTile]} >> 4u);
        }
        for (unsigned p = 0; p < kPixels; ++p) {
            no_grid = no_grid || steps[p] != steps[(p / kFadeTile) * kFadeTile + (p % kFadeTile + 4u) % kFadeTile];
        }
        for (unsigned f = 1u; f < kFadeSteps; ++f) {
            double mean = 0.0;
            for (unsigned p = 0; p < kPixels; ++p) {
                mean += steps[p] < f ? 1.0 : 0.0;
            }
            mean /= kPixels;
            double total = 0.0, peak = 0.0, low = 0.0;
            for (unsigned v = 0; v < kFadeTile; ++v) {
                for (unsigned u = 0; u < kFadeTile; ++u) {
                    if (u == 0u && v == 0u) {
                        continue;
                    }
                    double re = 0.0, im = 0.0;
                    for (unsigned p = 0; p < kPixels; ++p) {
                        const double m = (steps[p] < f ? 1.0 : 0.0) - mean;
                        const double a = -2.0 * 3.14159265358979 * (u * (p % kFadeTile) + v * (p / kFadeTile)) / kFadeTile;
                        re += m * std::cos(a);
                        im += m * std::sin(a);
                    }
                    const double power = re * re + im * im;
                    const double fu = (u < kFadeTile / 2u ? u : kFadeTile - u) / double(kFadeTile);
                    const double fv = (v < kFadeTile / 2u ? v : kFadeTile - v) / double(kFadeTile);
                    total += power;
                    peak = std::max(peak, power);
                    low += fu * fu + fv * fv <= 0.04 ? power : 0.0;
                }
            }
            worst_peak = std::max(worst_peak, peak / total);
            worst_low = std::max(worst_low, low / total);
        }
    }
    check(tile_read, "fade noise: a pixel's step is the tile's rank at the frame's place");
    check(no_grid, "fade noise: the steps do not repeat every four pixels");
    char line[160];
    std::snprintf(line, sizeof line, "fade noise: no strong frequency (largest share %.3f, under 0.05)", worst_peak);
    check(worst_peak < 0.05, line);
    std::snprintf(line, sizeof line, "fade noise: no clumps (low frequencies' share %.3f, under 0.07)", worst_low);
    check(worst_low < 0.07, line);
#ifdef GALAXY_FADE_PATTERN_HLSL
    std::FILE* file = nullptr;
#if defined(_MSC_VER)
    (void)fopen_s(&file, GALAXY_FADE_PATTERN_HLSL, "rb");
#else
    file = std::fopen(GALAXY_FADE_PATTERN_HLSL, "rb");
#endif
    std::string text;
    if (file != nullptr) {
        char buffer[4096];
        for (std::size_t got; (got = std::fread(buffer, 1, sizeof buffer, file)) != 0;) {
            text.append(buffer, got);
        }
        std::fclose(file);
    }
    // A checkout under core.autocrlf writes CRLF: the anchors below are LF, so the text is read as LF.
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    std::string table;
    for (unsigned p = 0; p < kPixels; ++p) {
        table += (p % kFadeTile == 0u ? "\n    " : " ") + std::to_string(kFadeNoise[p]) + "u,";
    }
    check(text.find("static const uint kFadeNoise[256] = {" + table + "\n};") != std::string::npos,
          "fade noise: the shader's tile is the header's");
    check(text.find("kBayer") == std::string::npos && text.find("& 3u;") == std::string::npos,
          "fade noise: the shader reads no 4x4 ordered pattern");
#endif
    std::set<unsigned> places;
    for (std::uint64_t frame = 0; frame < 256u; ++frame) {
        places.insert(fade_shift(frame));
    }
    check(fade_shift(0u) != fade_shift(1u) && places.size() >= 200u, "fade noise: the tile moves each frame, through most places");
}

// G10.15: the fade pattern the stencil holds (core/fade_stencil.h). The pattern's four writes give each pixel its
// step; a fading draw at step f keeps the pixels below f and its other side those at or above it: together every pixel
// once, none twice; the game's stencil keeps its own four bits.
void test_fade_stencil() {
    using namespace galaxy::render::core;
    constexpr unsigned kPixels = kFadeTile * kFadeTile;
    const unsigned shift = fade_shift(5u);
    unsigned steps[kPixels]{};
    for (unsigned b = 0; b < 4u; ++b) {
        const StencilState write = stencil_state(kStatePatternWrite | b << kStatePatternShift);
        for (unsigned p = 0; p < kPixels; ++p) {
            if (((fade_step(p % kFadeTile, p / kFadeTile, shift) >> b) & 1u) != 0u) {  // the program keeps the pixel: REPLACE
                steps[p] = (steps[p] & ~static_cast<unsigned>(write.write_mask)) | (kPatternReference & write.write_mask);
            }
        }
    }
    bool every_step = true, one_side = true;
    for (unsigned p = 0; p < kPixels; ++p) {
        every_step = every_step && (steps[p] >> kFadeStencilShift) == fade_step(p % kFadeTile, p / kFadeTile, shift) &&
                     (steps[p] & kGameStencilMask) == 0u;
    }
    // A solid the game fades itself (the traced player in first person) takes its own steps; every other draw is whole here.
    bool own_steps = galaxy::render::core::game_fade(0u) == kFadeSteps && galaxy::render::core::game_fade(NEBULA_ITEM_FAR) == kFadeSteps;
    for (unsigned f = 0u; f < kFadeSteps; ++f) {
        own_steps = own_steps && galaxy::render::core::game_fade(NEBULA_ITEM_FADE | f << NEBULA_ITEM_FAR_NEAR_SHIFT | NEBULA_ITEM_CATEGORY_MASK) == f;
    }
    check(own_steps, "a solid the game fades is drawn at its own steps, whatever the detail level");
    check(galaxy::render::cut_fade(0u) == 0u && galaxy::render::cut_fade(kFadeSteps / 2u - 1u) == 0u &&
              galaxy::render::cut_fade(kFadeSteps / 2u) == kFadeSteps && galaxy::render::cut_fade(kFadeSteps) == kFadeSteps,
          "a phone's far object is whole from half its share and else left out: never a fading form");
    const StencilState below = stencil_state(kStateFadeBelow), above = stencil_state(kStateFadeAbove);
    const auto passes = [](const StencilState& s, unsigned reference, unsigned value) {
        const unsigned r = reference & s.compare_mask, v = value & s.compare_mask;
        return s.front.compare == StencilCompare::Greater ? r > v : s.front.compare == StencilCompare::LessEqual ? r <= v : false;
    };
    unsigned shown[kFadeSteps + 1u]{};
    for (unsigned f = 1u; f < kFadeSteps; ++f) {
        for (unsigned p = 0; p < kPixels; ++p) {
            const bool a = passes(below, fade_reference(f), steps[p]), b = passes(above, fade_reference(f), steps[p]);
            one_side = one_side && a != b;
            shown[f] += a ? 1u : 0u;
        }
    }
    bool share = true;
    for (unsigned f = 1u; f < kFadeSteps; ++f) {
        share = share && shown[f] == f * kPixels / kFadeSteps;
    }
    check(every_step, "fade pattern: the pattern's four writes give each pixel its step and leave the game's bits");
    check(one_side, "fade pattern: a cross-fade's two sides share no pixel and leave none");
    check(share, "fade pattern: a fade of f steps keeps f pixels of every 16");
    test_fade_noise();
    check(below.write_mask == 0u && above.write_mask == 0u && below.draw_reference && below.compare_mask == kFadeStencilMask,
          "fade pattern: a fading draw tests the steps alone and writes nothing");
    const StencilState erase = stencil_state(kStatePatternErase);
    check(erase.write_mask == kFadeStencilMask && erase.front.pass == StencilOp::Replace && erase.front.compare == StencilCompare::Always,
          "fade pattern: the erase writes the four steps' bits, all of them");
    // NEBULA_STENCIL_VOLUME_CLAMPED: the volume's count (back faces add, front faces take, wrapping, where the depth passes,
    // behind the surface under the volume material's GEQUAL), in the game's four bits, the shape's depth clamped.
    const StencilState clamped = stencil_state(NEBULA_STATE_STENCIL(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME_CLAMPED));
    check(clamped.enabled && clamped.front.pass == StencilOp::TakeWrap && clamped.back.pass == StencilOp::AddWrap &&
              clamped.depth_clamp && clamped.write_mask == kGameStencilMask && clamped.compare_mask == kGameStencilMask,
          "clamped volume: the volume's count, its depth clamped");
    check(NEBULA_STATE_STENCIL(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME_CLAMPED) ==
              (NEBULA_STATE_STENCIL(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME) | 1u << 22u),
          "clamped volume: the volume's bit with operation bits 1");
    const StencilState volume = stencil_state(NEBULA_STATE_STENCIL(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME));
    check(!volume.depth_clamp, "volume: clipped as ever");
    const StencilState if_zero = stencil_state(NEBULA_STATE_STENCIL(NEBULA_STENCIL_IF_ZERO, NEBULA_STENCIL_KEEP));
    check(volume.enabled && volume.front.pass == StencilOp::TakeWrap && volume.back.pass == StencilOp::AddWrap &&
              volume.write_mask == kGameStencilMask && if_zero.front.compare == StencilCompare::Equal &&
              if_zero.compare_mask == kGameStencilMask && !if_zero.draw_reference && !stencil_state(0u).enabled,
          "fade pattern: the game's stencil keeps its four bits and its tests");
    // The traced frame's fill (kStateFillPark, kStateFillHeld, kStateParkClear) on a stencil's values, as the GPU
    // applies them: the test through the compare mask against the reference, REPLACE or ZERO through the write mask.
    const auto apply = [](const StencilState& s, unsigned value) {
        const unsigned ref = kParkStencilBit & s.compare_mask, seen = value & s.compare_mask;
        const bool pass = s.front.compare == StencilCompare::Always || (s.front.compare == StencilCompare::Equal && ref == seen) ||
                          (s.front.compare == StencilCompare::NotEqual && ref != seen);
        if (!pass) {
            return std::pair<bool, unsigned>{false, value};
        }
        const unsigned written = s.front.pass == StencilOp::Replace ? kParkStencilBit : 0u;
        return std::pair<bool, unsigned>{true, (value & ~static_cast<unsigned>(s.write_mask)) | (written & s.write_mask)};
    };
    const std::uint32_t fill = NEBULA_STATE_STENCIL(NEBULA_STENCIL_IF_SET, NEBULA_STENCIL_ZERO);
    const StencilState park = stencil_state(fill | kStateFillPark), held = stencil_state(fill | kStateFillHeld),
                       clear = stencil_state(NEBULA_STATE_STENCIL(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_ZERO) | kStateParkClear);
    const auto marked = apply(park, 0x03u), unmarked = apply(park, 0x00u);
    check(marked.first && marked.second == kParkStencilBit && !unmarked.first && unmarked.second == 0u && park.draw_reference,
          "traced fill: at its place the game's bits clear where it draws, the bit parked there alone");
    const auto drawn = apply(held, kParkStencilBit | 0x02u), undrawn = apply(held, 0x05u);
    check(drawn.first && drawn.second == 0x02u && !undrawn.first && undrawn.second == 0x05u,
          "traced fill: held, it draws where the bit stands alone and clears it, the game's later bits kept");
    const auto cleared = apply(clear, kParkStencilBit | 0x01u);
    check(cleared.first && cleared.second == 0x01u && clear.write_mask == kParkStencilBit,
          "traced fill: the player's visible draws clear the bit alone");
    check((stencil_state(kStateFadeBelow).compare_mask & kParkStencilBit) != 0u,
          "traced fill: the bit is a step bit (a draw fades beside it by the parked form alone)");
    // A draw that fades while the mark is parked (the traced player, drawn after the game's fill): the steps by halves in
    // the three bits under it, so it fades in eighths, and the mark and the game's bits are as they were at every point.
    const StencilState beside = stencil_state(kStateFadeParked), erase_beside = stencil_state(kStatePatternEraseParked);
    bool kept = true, alike = true, eighths = true, spread = true;
    unsigned last = 0u;
    for (unsigned f = 1u; f < kFadeSteps; ++f) {
        unsigned count = 0u;
        for (unsigned p = 0; p < kPixels; ++p) {
            bool seen[2]{};
            for (const unsigned mark : {0u, kParkStencilBit}) {
                unsigned value = mark | 0x05u;
                for (unsigned b = 0; b < pattern_writes(true); ++b) {
                    const unsigned mask = stencil_state(kStatePatternWrite | b << kStatePatternShift).write_mask;
                    if (((fade_step(p % kFadeTile, p / kFadeTile, shift) >> pattern_step_bit(b, true)) & 1u) != 0u) {
                        value = (value & ~mask) | (kPatternReference & mask);
                    }
                }
                kept = kept && (value & (kParkStencilBit | kGameStencilMask)) == (mark | 0x05u);
                seen[mark != 0u ? 1u : 0u] = passes(beside, parked_fade_reference(f), value);
                kept = kept && (value & ~static_cast<unsigned>(erase_beside.write_mask)) == (mark | 0x05u);
            }
            alike = alike && seen[0] == seen[1];
            count += seen[0] ? 1u : 0u;
        }
        eighths = eighths && count != 0u && count < kPixels && count % (kPixels / 8u) == 0u;
        spread = spread && count >= last && (f % 2u != 0u || count == f * kPixels / kFadeSteps);
        last = count;
    }
    check(kept && beside.write_mask == 0u, "fade beside the fill's mark: its writes and its erase leave the mark and the game's bits");
    check(alike, "fade beside the fill's mark: the same pixels where the mark stands and where it does not");
    check(eighths && spread, "fade beside the fill's mark: an eighth more each two steps, never none, never whole");
}

// A render thread as RenderCore's (render_thread_main): a queued list waits while a slot of the playing sequence before
// t = 1 is due, a replaced sequence's frame is walked unseen (as long as a picture), a picture takes `cost` of the thread
// and is shown when done, no closer than the panel's shortest interval. No std distributions: the same on every library.
struct GlideLoad {
    std::int64_t base = 0;   // a picture's cost in ticks
    std::int64_t slow = 0;   // one in `every` costs from `slow` to `slow_most`
    std::int64_t slow_most = 0;
    unsigned every = 0u;
};

struct GlideResult {
    double rate = 0.0;           // pictures a second after the first 5 s
    double rate_least = 1e9;     // the slowest whole second's
    double error_rms_ms = 0.0;   // shown animation time against real time: the spread about its mean
    double error_most_ms = 0.0;
    std::int64_t wait_most = 0;  // the longest a list waited for the render thread
    unsigned unseen_run = 0u;    // the most sequences in a row that ended with nothing of them shown
    std::size_t lists = 0, taken = 0;
    std::uint64_t decisions = 1469598103934665603ull;  // FNV-1a of every picture's slot, t, kind and period
};

GlideResult glide_run(SimDisplay& display, const GlideLoad& load, int seconds) {
    FrameSchedule schedule(display, kFrequency);
    schedule.configure(interpolated_frames_per_game_frame(display.rate), 0);
    std::uint32_t seed = 20261229u;
    const auto random = [&seed](std::uint32_t below) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % below;
    };
    const std::int64_t panel = kFrequency / 240;
    const std::int64_t begin = kFrequency;
    const std::int64_t end = begin + seconds * kFrequency;
    const std::int64_t warm = begin + 5 * kFrequency;
    std::int64_t now = begin;
    std::int64_t shown_last = 0;
    std::int64_t cost = load.base;
    std::int64_t step_playing = 0, step_waiting = 0;
    unsigned unseen = 0u;
    int k = 0;
    GlideResult r;
    std::vector<std::pair<std::int64_t, double>> shown;  // shown at, content
    const auto step_of = [begin](int i) { return begin + static_cast<std::int64_t>(std::llround(i * kStep)); };
    const auto mix = [&r](std::int64_t v) {
        r.decisions = (r.decisions ^ static_cast<std::uint64_t>(v)) * 1099511628211ull;
    };
    const auto draw_cost = [&] {
        cost = load.every != 0u && random(load.every) == 0u
                   ? load.slow + random(static_cast<std::uint32_t>(load.slow_most - load.slow + 1))
                   : load.base;
        const double ms = static_cast<double>(cost) * 1000.0 / kFrequency;
        display.gpu_ms = display.gpu_ms <= 0.0 ? ms : 0.9 * display.gpu_ms + 0.1 * ms;
        return cost;
    };
    const auto record = [&](const SchedulePicture& picture) {
        const ScheduleSequence& s = schedule.sequence();
        const double t = picture.kind == SchedulePicture::Kind::Frame ? 1.0 : picture.t;
        const double content = static_cast<double>(s.step_qpc) + t * kStep;
        mix(picture.slot);
        mix(std::llround(picture.t * 1e6));
        mix(static_cast<int>(picture.kind));
        mix(schedule.slot_period());
        const std::int64_t spent = draw_cost();
        if (picture.kind == SchedulePicture::Kind::Generated) schedule.generated_drawn(static_cast<std::uint64_t>(spent), true);
        now += spent;
        // Ready before its slot (a picture started on time): shown when ready, as a variable display and a tearing chain do.
        shown_last = std::max(now, shown_last + panel);
        shown.emplace_back(shown_last, content);
    };
    const auto supersede = [&] {
        const bool nothing = schedule.sequence().active && schedule.sequence().next == 0u;
        if (schedule.supersede()) {
            unseen = nothing ? unseen + 1u : 0u;
            r.unseen_run = std::max(r.unseen_run, unseen);
            now += draw_cost();  // its frame walked unseen
        }
    };
    const auto begin_waiting = [&] {
        supersede();
        step_playing = step_waiting;
        schedule.begin_waiting(now);
    };
    while (now < end) {
        display.now = now;
        const std::int64_t step = step_of(k);
        const std::int64_t arrived = step + kFrequency / 1000 + static_cast<std::int64_t>((k * 29 % 16) * (kFrequency / 16'000));
        const bool queued = arrived <= now;
        const bool due = schedule.busy() && schedule.slot_due() <= now;
        const bool picture_first =
            due && (!queued || !schedule.sequence().active || schedule.sequence().next == 0u || schedule.slot_t() < 1.0 - 1e-3);
        if (queued && !picture_first) {
            r.wait_most = std::max(r.wait_most, now - arrived);
            ++r.taken;
            if (const SchedulePicture p = schedule.show_unseen(now); p.kind != SchedulePicture::Kind::None) record(p);
            if (schedule.waiting()) begin_waiting();
            schedule.note_step(now, 0u);
            schedule.start(now, arrived, step, false);
            if (schedule.waiting()) step_waiting = step; else step_playing = step;
            ++k;
        } else if (due) {
            SchedulePicture p = schedule.next(now, false);
            if (p.kind == SchedulePicture::Kind::Begin) {
                begin_waiting();
                p = schedule.next(now, false);
            }
            if (p.kind == SchedulePicture::Kind::Generated || p.kind == SchedulePicture::Kind::Frame) {
                if (p.kind == SchedulePicture::Kind::Frame) unseen = 0u;
                record(p);
            }
        } else {
            now = schedule.busy() ? std::max(now + 1, std::min(arrived, schedule.slot_due())) : std::max(now + 1, arrived);
        }
    }
    r.lists = static_cast<std::size_t>((end - begin) / static_cast<std::int64_t>(kStep));
    std::vector<int> per_second(static_cast<std::size_t>(seconds), 0);
    double sum = 0.0, squares = 0.0;
    std::size_t n = 0;
    for (const auto& [at, content] : shown) {
        if (at < warm || at >= end) continue;
        ++per_second[static_cast<std::size_t>((at - begin) / kFrequency)];
        const double offset = (content - static_cast<double>(at)) * 1000.0 / kFrequency;
        sum += offset;
        squares += offset * offset;
        ++n;
    }
    const double mean = n != 0u ? sum / static_cast<double>(n) : 0.0;
    r.error_rms_ms = n != 0u ? std::sqrt(std::max(0.0, squares / static_cast<double>(n) - mean * mean)) : 0.0;
    for (const auto& [at, content] : shown) {
        if (at >= warm && at < end) {
            r.error_most_ms = std::max(r.error_most_ms, std::abs((content - static_cast<double>(at)) * 1000.0 / kFrequency - mean));
        }
    }
    for (int s = 5; s < seconds; ++s) r.rate_least = std::min(r.rate_least, static_cast<double>(per_second[static_cast<std::size_t>(s)]));
    r.rate = static_cast<double>(n) / static_cast<double>(seconds - 5);
    return r;
}

constexpr std::int64_t tenths_ms(int tenths) { return kFrequency / 10'000 * tenths; }

// A 240 Hz variable display (the cap from a margin of 0.1 ms: 234 Hz), and a tearing one with VSync off whose kind the
// game cannot know (240 Hz slots on the pacer's clock): the frame rate 240, in-between pictures on. A
// picture that takes longer than a 1/240 s slot lowers the rate by what it takes, never to 180 or 120, and each picture
// shows the game's time of the moment it is drawn.
void test_variable_glide() {
    struct Case {
        const char* name;
        GlideLoad load;
        double cost_ms;  // the mean picture's
    };
    const Case cases[] = {
        {"3.0 ms", {tenths_ms(30), 0, 0, 0u}, 3.0},
        {"4.0 ms, one in 20 of 5-6 ms", {tenths_ms(40), tenths_ms(50), tenths_ms(60), 20u}, 4.075},
        {"4.0 ms, one in 5 of 5-6 ms", {tenths_ms(40), tenths_ms(50), tenths_ms(60), 5u}, 4.3},
        {"4.6 ms", {tenths_ms(46), 0, 0, 0u}, 4.6},
        {"5.0 ms", {tenths_ms(50), 0, 0, 0u}, 5.0},
        {"7.0 ms", {tenths_ms(70), 0, 0, 0u}, 7.0},
    };
    for (int kind = 0; kind < 2; ++kind) for (const Case& c : cases) {
        SimDisplay display = display_at(240.0, false);
        const bool variable = kind == 0;
        const double cap = variable ? variable_refresh_cap_hz(1.0 / 240.0, 0.0001) : 240.0;
        display.vsync_on = variable;
        display.variable = variable;
        display.tearing = !variable;
        display.cap = cap;
        const char* where = variable ? "variable refresh" : "VSync off, tearing";
        const GlideResult r = glide_run(display, c.load, 30);
        const double ideal = std::min(cap, 1000.0 / c.cost_ms);
        std::printf("%s %-28s rate %6.1f (slowest second %5.0f) of %6.1f, animation error rms %.2f ms most %.2f ms, "
                    "list wait %.1f ms, unseen in a row %u, lists %zu of %zu\n",
                    variable ? "vrr " : "tear", c.name, r.rate, r.rate_least, ideal, r.error_rms_ms, r.error_most_ms,
                    static_cast<double>(r.wait_most) * 1000.0 / kFrequency, r.unseen_run, r.taken, r.lists);
        char what[200];
        std::snprintf(what, sizeof what, "%s, %s: the rate near %.0f in every second", where, c.name, ideal);
        check(r.rate >= ideal * 0.95 && r.rate_least >= ideal * 0.93, what);
        std::snprintf(what, sizeof what, "%s, %s: the game's time shown evenly", where, c.name);
        check(r.error_rms_ms < 2.5 && r.error_most_ms < 7.0, what);
        std::snprintf(what, sizeof what, "%s, %s: no step or frame starved", where, c.name);
        check(r.taken + 2u >= r.lists && r.wait_most < static_cast<std::int64_t>(kStep) && r.unseen_run <= 1u, what);
    }
}

// The frame rate Unrestricted on a tearing display: each picture follows the one before, with no rung either.
void test_unlimited_glide() {
    SimDisplay display = display_at(240.0, false);
    display.tearing = true;
    display.rate = std::numeric_limits<double>::infinity();
    const GlideResult r = glide_run(display, {tenths_ms(46), 0, 0, 0u}, 30);
    std::printf("tear Unrestricted, 4.6 ms        rate %6.1f, animation error rms %.2f ms most %.2f ms\n", r.rate,
                r.error_rms_ms, r.error_most_ms);
    check(r.rate >= 205.0 && r.rate_least >= 200.0 && r.error_rms_ms < 2.5 && r.unseen_run <= 1u,
          "VSync off, tearing, Unrestricted, 4.6 ms: what the card makes, not 180");
}

// Fixed displays (and tearing ones known to be fixed) decide as 2.0.2 did: these are its decisions (every picture's slot, t, kind and slot period) over the
// same loads, taken from its code. A display with its vblanks timed (VSync on) and a tearing one (VSync off), at 240 and
// 144 Hz. A single slow picture costs no rung.
void test_fixed_ladder_kept() {
    struct Case {
        double refresh;
        bool timed;
        GlideLoad load;
        std::uint64_t decisions;
    };
    const GlideLoad light{tenths_ms(30), 0, 0, 0u};
    const GlideLoad brief{tenths_ms(34), tenths_ms(50), tenths_ms(60), 20u};
    const GlideLoad near4{tenths_ms(40), tenths_ms(50), tenths_ms(60), 5u};
    const GlideLoad heavy{tenths_ms(52), 0, 0, 0u};
    const Case cases[] = {
        {240.0, true, light, 12232319371800312419ull},  {240.0, true, brief, 12232319371800312419ull},
        {240.0, true, near4, 6460484538518181241ull},   {240.0, true, heavy, 6573167112422196856ull},
        {240.0, false, light, 472755422408859171ull},   {240.0, false, brief, 472755422408859171ull},
        {240.0, false, near4, 7623827432647013283ull},  {240.0, false, heavy, 2814956898318178015ull},
        {144.0, true, near4, 5167714860929185776ull},   {144.0, false, heavy, 7423385678801611772ull},
    };
    for (const Case& c : cases) {
        SimDisplay display = display_at(c.refresh, c.timed);
        const GlideResult r = glide_run(display, c.load, 30);
        char what[200];
        std::snprintf(what, sizeof what, "fixed %.0f Hz %s, load %lld: 2.0.2's decisions (%lluull; rate %.1f)", c.refresh,
                      c.timed ? "on its vblanks" : "tearing", static_cast<long long>(c.load.base),
                      static_cast<unsigned long long>(r.decisions), r.rate);
        check(r.decisions == c.decisions, what);
    }
    SimDisplay display = display_at(240.0, true);
    const GlideResult one = glide_run(display, {tenths_ms(30), tenths_ms(100), tenths_ms(100), 2000u}, 30);
    check(one.rate > 235.0 && one.rate_least > 225.0, "fixed 240 Hz: a rare slow picture costs its slots, not a rung");
}

}  // namespace

// The still picture under the settings and the HOME Menu (StillSlots): shown again in every slot no other present
// was made in, its own present before not counted as one.
void test_still_slots() {
    constexpr std::int64_t kPeriod = 60606;  // 165 Hz, in ticks of 10 MHz
    const auto shown_in = [](bool told, int own_every) {
        StillSlots slots;
        std::int64_t present = 1000;  // the last present's moment
        slots.enter(present, kPeriod, present);
        int shown = 0;
        for (int slot = 1; slot <= 1650; ++slot) {
            const std::int64_t due = slots.due();
            check(due == 1000 + slot * kPeriod, "the slots are a period apart");
            // The game's own picture, made just before the slot.
            if (own_every != 0 && slot % own_every == 0) {
                present = due - kPeriod / 4;
                ++shown;
            }
            if (slots.take(due, kPeriod, present)) {
                present = due + 300;
                if (told) slots.presented(present);
                ++shown;
            }
        }
        return shown;
    };
    check(shown_in(true, 0) == 1650, "a still picture in every slot of 165 Hz");
    check(shown_in(true, 3) == 1650, "beside the game's own at 55 a second: one a slot, no more");
    // Its own present counted as the next slot's was every second slot (2.0.0; kept on phones and with VSync off).
    check(shown_in(false, 0) == 825, "not told of its own present: every second slot");
    check(StillSlots::every_slot(true) && !StillSlots::every_slot(false), "every slot with VSync, on a computer");

    // Slots gone by (a hitch) are left out, not caught up with; the one running is kept.
    StillSlots late;
    late.enter(0, kPeriod, 1);
    check(late.take(5 * kPeriod + kPeriod / 2, kPeriod, 1), "the slot after a hitch shows");
    check(late.due() == 5 * kPeriod, "the slot running is the next, the four before it are left out");
    // The menu closed, the game covered or in the background: no slot, and a new start from the next menu.
    late.leave();
    check(late.due() == 0, "outside: no slot");
    late.enter(100 * kPeriod, kPeriod, 7);
    check(late.due() == 101 * kPeriod, "in again: a period from now");
    // An unlimited rate: always due, never ahead of now.
    StillSlots unlimited;
    unlimited.enter(500, 0, 1);
    check(unlimited.due() == 500 && unlimited.take(900, 0, 1) && unlimited.due() == 500, "unlimited: due at once");
}

int main() {
    test_vblanks_per_slot();
    test_still_slots();
    test_timed_vblanks();
    test_locked_rate();
    test_free_running();
    test_starts_at_arrival();
    test_varying_lateness();
    test_every_rate();
    test_lead_at_multiples();
    test_variable_clock();
    test_variable_refresh();
    test_display_model();
    test_lead_bounds();
    test_display_model_asked();
    test_display_model_answers();
    test_display_queue();
    test_arrival_clock();
    test_unlimited();
    test_stall();
    test_no_slot_clock_left();
    test_clock_steps_back();
    test_rate_not_a_number();
    test_moment_far_ahead();
    test_resume_after_stall();
    test_variable_jitter();
    test_variable_glide();
    test_unlimited_glide();
    test_fixed_ladder_kept();
    test_waiting();
    test_gpu_governor();
    test_cadence_governor();
    test_walk_pairing();
    test_walk_pairing_over_missed_sequences();
    test_configure();
    test_rate_steps();
    test_refresh_proof();
    test_below_range();
    test_refresh_cap();
    test_variable_step_unlocked();
    test_published_interval();
    test_arbiter_variable_cap();
    test_arbiter_resolution_first();
    test_arbiter_returns_by_trial();
    test_arbiter_pressure();
    test_steady_hold();
    test_arbiter_pictures_alone();
    test_black_pictures_are_presented();
    test_own_work();
    test_arbiter_before_a_miss();
    test_arbiter_warming();
    test_game_mode_ceiling();
    test_capped_frames_keep_their_refresh();
    test_slow_gpu_shows_what_it_makes();
    test_detail_governor();
    test_far_scenery_comes_back();
    test_governors_sustained_load();
    test_fade_stencil();
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("frame schedule: all passed\n");
    return 0;
}
