// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// When each picture between two game frames is shown and which moment of the game it shows (I-016): the present slot
// clock, the game frames' arrival clock, the step clock's delay, the two governors that lower the generated pictures
// when they would cost the game its frames, a sequence replaced before its frame, and the walk's history pairing.
// RenderCore draws what it answers. It has no renderer and no clock of its own: every call is given the time, and the
// display and the GPU are asked through ScheduleDisplay, so frame_schedule_tests.cpp drives it with simulated displays.
//
// A game frame's sequence: its generated pictures at t in (0, 1) on the present slots, then the frame itself (t = 1).
// It starts when its list arrives (I-004): its reference, the moment of t = 0, is its step's moment plus the step
// clock's delay. A list that arrives while a sequence plays waits for its reference: the slots before it show the
// sequence before at their own t (N-1084), never the frame before early. At its reference it replaces the sequence
// before (at rates that are not multiples of 60 that is the normal end): that one's frame is then walked unseen, for
// what later frames read of it. A slot at or before a sequence's reference with none before it to show waits. On a slot
// clock of k times 60 that the step keeps to (the locked vblanks, or the pacer's own clock) a sequence takes lead 1/k,
// so its last slot shows the frame itself and none is walked unseen (I-002).
//
// The display model (G2.3.1, FM 2.16 target 3). Where the platform says when a picture presented now will be shown and
// when the last one was (ScheduleDisplay::display_time, last_shown), a slot on the display's vblanks is the refresh the
// picture is drawn for: its t is that refresh's, and the picture starts a display lead before it (slot_due). The lead
// follows the pictures shown, as Android's presentation times do (present_slots.h PresentDepth): it is sized from the
// time each picture needed from its start (the worst a window, of loads and play), never under the least the display
// allows (the time from a present to the refresh that shows it), and moves only while a wipe covers the screen or a
// scene loads, but for one step up in play to stop repeated misses. The sequences' references hold the lead
// (display_delay_qpc), moved by the step delay's bounds, so the content keeps to the wall clock. A platform with no answers keeps lead 0: its slots
// are the moments the pictures start, as before.
// A swap chain whose presents ask no time (Direct3D's flip model, ScheduleDisplay::present_queue) is paced by its own
// queue: each picture is presented as soon as it is ready and the frame latency object lets it go, and is shown at the
// refresh after the one before it or at the first a present made at its start reaches, whichever is later. That refresh
// is the one it is drawn for (next): nothing holds the render thread between a picture's work and its Present. Where no
// picture before it waits in the queue, a start before the slot waits for the moment from which a present reaches the
// slot (slot_due), so no picture is shown early. Its lead is at most the queue's depth above its least
// (present_slots.h), the most the queue lets a picture wait for its refresh.
//
// Gliding (glides()). Where a picture is shown when presented (a variable display, a tearing swap chain) and the slots are
// not vblanks, no picture has a refresh to be even against. The slots then keep only the cap: a picture that starts late
// is drawn for the moment it starts, and no rung of generated pictures is taken for the card's time, so the rate is what
// the card makes. On vblanks nothing of this applies: whole slots a step, as before.

#include "galaxy/game_step.h"
#include "galaxy/render/present_slots.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace galaxy::render {

// A picture the display showed, as a display model reports it (ScheduleDisplay::last_shown).
struct ShownPicture {
    std::int64_t slot = 0;      // the refresh it was drawn for
    std::int64_t earliest = 0;  // the first refresh it could have reached, from when it was ready to present
    std::int64_t shown = 0;     // the refresh that showed it
    std::int64_t margin = 0;    // how long before the last present that still reaches its slot it was ready
    std::int64_t period = 0;    // the refresh period
};

// The display model of a swap chain that tells which refresh showed each present (Direct3D's frame statistics,
// dxgi_pacing.h). Each present is noted with the refresh the schedule drew it for, when it was ready to present (before
// any wait for the swap chain's queue) and when the present call was made; each report of a present shown gives the
// refreshes the swap chain's queue and the compositor held it past the first refresh after its call. Their least over
// a second of reports is the model's `held`: a picture presented at p is shown at the first refresh after p and held
// refreshes more. Answers stop a second after the last report (a hidden window, frame generation's swap chain).
// A swap chain that takes a present's time (Vulkan present timing, renderer_vk.cpp, G2.3.2) holds a picture to the
// refresh it asked for: such a present tells the display's own hold only where that refresh was no later than the
// model's for its call, or where it was shown later than asked; a window of reports with none keeps the last `held`.
class DisplayModel {
public:
    // `frequency`: the clock's ticks a second.
    explicit DisplayModel(std::int64_t frequency) noexcept : frequency_(frequency) {}
    // The most refreshes a display holds a picture past the first after its present (Android's compositor: 2); a present
    // held longer was held by a stall (displayed).
    static constexpr std::int64_t kStallHeld = 2;
    // A present of the platform's increasing `id`: drawn for `slot` (0: a picture with no slot, not reported back),
    // ready at `ready`, its call at `call`; `asked`: the present asked the display for the refresh `slot`. An id not
    // above the last starts the model again (a new swap chain).
    void presented(std::uint64_t id, std::int64_t slot, std::int64_t ready, std::int64_t call,
                   bool asked = false) noexcept;
    // The display showed present `id` at the refresh `shown`, the refreshes `period` apart.
    void displayed(std::uint64_t id, std::int64_t shown, std::int64_t period) noexcept;
    // When a picture presented at `present` will be shown; false with no report in the second before it.
    [[nodiscard]] bool display_time(std::int64_t present, std::int64_t& shown) const noexcept;
    // The same behind the presents before it, on a swap chain whose queue shows every present in order, one a refresh
    // (a flip model's): display_time's refresh, or the refresh after the one the newest present is due at (the first
    // after its call and `held` more), whichever is later.
    [[nodiscard]] bool queue_time(std::int64_t present, std::int64_t& shown) const noexcept;
    // The newest picture with a slot shown since the last call.
    [[nodiscard]] bool take_shown(ShownPicture& picture) noexcept;
    // The refreshes the display holds a picture past the first after its present (the least of the last window).
    [[nodiscard]] std::int64_t held() const noexcept { return held_; }
    void reset() noexcept { *this = DisplayModel{frequency_}; }

private:
    // The first refresh after `moment`.
    [[nodiscard]] std::int64_t first_after(std::int64_t moment) const noexcept;

    std::int64_t frequency_;
    struct Present {
        std::uint64_t id = 0;
        std::int64_t slot = 0;
        std::int64_t ready = 0;
        std::int64_t call = 0;
        std::int64_t shown = 0;  // the refresh that showed it (0: not reported)
        bool asked = false;
    };
    std::array<Present, 16> presents_{};
    std::size_t next_ = 0;
    std::uint64_t last_id_ = 0;
    std::uint64_t last_displayed_ = 0;
    std::int64_t refresh_ = 0;  // a refresh moment (the latest shown)
    std::int64_t period_ = 0;
    std::int64_t held_ = -1;    // -1: no report yet
    std::int64_t window_held_ = -1;
    std::int64_t window_start_ = 0;
    ShownPicture shown_{};
    bool fresh_ = false;
};

// The vblanks per present slot for a rate on a display of `refresh` hertz: a whole number, the rate kept above 60.
[[nodiscard]] std::int64_t vblanks_per_slot(double refresh, double rate);

// k when a slot clock of `rate` hertz is k times the game's 60 steps a second within 0.2 % (galaxy/step_lock.h
// kStepLockNear), else 0.
[[nodiscard]] std::int64_t slots_per_step(double rate);

// The slots of a still picture under a native overlay (the HOME Menu's paused game, the settings), where the game
// presents its picture 60 times a second and the schedule runs no sequence: each slot with no present in it shows the
// picture again, so the display keeps the rate play had. 2.0.0 asked for the time of the last present, its own too: the
// picture shown again in one slot counted for the next, and a present that ended after its slot for two, so a 165 Hz
// monitor's menus ran at 120 a second and less.
class StillSlots {
public:
    // Whether the slots are filled, every one (with VSync, on a computer). Elsewhere every second free one is, as in
    // 2.0.0: a phone's battery notices the others and its player does not, and with no VSync the picture is shown at once
    // whatever the display does.
    [[nodiscard]] static constexpr bool every_slot(bool vsync) noexcept {
#if defined(__ANDROID__)
        (void)vsync;
        return false;
#else
        return vsync;
#endif
    }
    void leave() noexcept { due_ = 0; }
    // `present`: when the last present was made (any distinct value for each one).
    void enter(std::int64_t now, std::int64_t period, std::int64_t present) noexcept {
        if (due_ == 0) {
            due_ = now + period;
            present_ = present;
        }
    }
    [[nodiscard]] std::int64_t due() const noexcept { return due_; }
    // The slot due at `now` is taken: whether the picture is shown again in it (presented() then).
    [[nodiscard]] bool take(std::int64_t now, std::int64_t period, std::int64_t present) noexcept {
        const bool still = present == present_;
        present_ = present;
        due_ += period;
        if (now - due_ >= period && period > 0) {
            due_ += (now - due_) / period * period;  // slots gone by are left out, never the one running
        }
        return still;
    }
    // The picture was shown again, by the present made at `present`. Not told (every_slot false), its present counts as one
    // of the next slot's.
    void presented(std::int64_t present) noexcept { present_ = present; }

private:
    std::int64_t due_ = 0;      // the next slot; 0 outside
    std::int64_t present_ = 0;  // the last present as the slot before was done
};

// The last picture held at a level rate while no new one comes (GitHub #154). A variable refresh display refreshes as the
// presents come: a start or a scene change that stops them lets the panel fall to the bottom of its range and back, which
// its brightness shows as a flicker. Where the display shows a present where it lands (ScheduleDisplay::
// shows_when_presented), the last picture is presented again at the rate the pictures before it had: while a scene loads
// from a picture and a quarter past its time, in play only after a stall of a tenth of a second, so a picture that is merely late
// is not preceded by a repeat. Out of a load the hold ends after five seconds: a game paused behind another program is
// not drawn again for ever.
class SteadyHold {
public:
    // `frequency`: the clock's ticks a second.
    explicit SteadyHold(std::int64_t frequency) noexcept : frequency_(frequency), interval_(frequency / 60), least_(frequency / 60) {}
    // The shortest time between two of the pictures the settings ask for. The held rate is never above it: pictures
    // that come bunched after a stall say nothing of the rate.
    void set_least(std::int64_t period) noexcept { least_ = std::max(period, frequency_ / 1000); }
    // The renderer's last present (0: none). One not seen before is a picture of the game's own.
    void shown(std::int64_t present) noexcept {
        if (present == 0 || present == seen_) return;
        // A gap past a 24th of a second is a stall, not the pictures' rate.
        if (const std::int64_t gap = present - before_; before_ != 0 && gap > 0 && gap <= frequency_ / 24) {
            interval_ += (gap - interval_) / 8;
        }
        seen_ = before_ = last_ = present;
        holding_ = false;
    }
    // When the last picture is due again; 0: there is none.
    [[nodiscard]] std::int64_t due(bool loading) const noexcept {
        if (last_ == 0) return 0;
        if (holding_) return !loading && last_ - from_ >= 5 * frequency_ ? 0 : last_ + interval();
        // Past twice the time, so pictures at half the settings' rate (a movie's 30) are not filled between.
        const std::int64_t first = 2 * interval() + interval() / 4;
        return last_ + (loading ? first : std::max(first, frequency_ / 10));
    }
    // The picture due at due() was presented again, or could not be, at `now`; `present`: the renderer's last present
    // after it. The next one keeps the grid unless it is a whole interval behind.
    void repeated(bool loading, std::int64_t now, std::int64_t present) noexcept {
        const std::int64_t at = due(loading);
        last_ = holding_ && now - at < interval() ? at : now;
        if (!holding_) from_ = last_;
        holding_ = true;
        seen_ = present;
        before_ = 0;
    }
    // No hold is possible now (a sequence plays, the window is out of sight, a fixed display): the next picture starts again.
    void leave() noexcept {
        last_ = before_ = 0;
        holding_ = false;
    }
    [[nodiscard]] bool holding() const noexcept { return holding_; }
    // The time held between presents: the mean between the last pictures, or set_least's where that is longer.
    [[nodiscard]] std::int64_t interval() const noexcept { return std::max({interval_, least_, frequency_ / 1000}); }

private:
    std::int64_t frequency_;
    std::int64_t interval_;
    std::int64_t least_;
    std::int64_t seen_ = 0;    // the renderer's last present taken
    std::int64_t before_ = 0;  // the game picture before, for the interval (0 after a hold)
    std::int64_t last_ = 0;    // the present the next one is measured from
    std::int64_t from_ = 0;    // the first of the presents held
    bool holding_ = false;
};

struct ScheduleSettings {
    double present_rate = 0.0;
    bool vsync = false;
};

// What the schedule asks of the settings, the display and the renderer.
class ScheduleDisplay {
public:
    virtual ~ScheduleDisplay() = default;
    // The present rate the settings ask for (render_config.h present_frame_rate; infinite for an unlimited rate) and
    // whether VSync is on.
    [[nodiscard]] virtual ScheduleSettings settings() const = 0;
    // The display's vblanks: true where pictures show whole from a refresh on and the vblanks are timed.
    [[nodiscard]] virtual bool vblank_grid(std::int64_t& vblank, std::int64_t& period) const = 0;
    // The slot clock in use is the present pacer's own, at the pictures' rate, not the display's vblanks: the display's
    // refreshes follow the presents (variable refresh). `cap`: the rate the display is held under, in hertz (0: none);
    // the pictures' rate is the player's limit at or under it, else the cap.
    [[nodiscard]] virtual bool variable_refresh(double& cap) const {
        cap = 0.0;
        return false;
    }
    // A picture is shown when it is presented, at any interval: a variable display, or a tearing swap chain (VSync off) on
    // a display not known to be fixed. RenderCore leaves out Android's variable refresh, which lands pictures on the
    // panel's vsync grid, and the presents' proof, which holds them to its own rate. The schedule then glides where its
    // slots are not vblanks: see FrameSchedule::glides.
    [[nodiscard]] virtual bool shows_when_presented() const {
        double cap = 0.0;
        return variable_refresh(cap);
    }
    // A generated picture's GPU time in milliseconds as the renderer estimates it (a scene's walk); 0 when unknown.
    [[nodiscard]] virtual double generated_gpu_ms() const = 0;
    // The temporal upscaler runs on generated pictures.
    [[nodiscard]] virtual bool temporal_upscaling() const = 0;
    virtual void suspend_temporal_upscaling(double generated_ms) = 0;
    // The generated pictures' measured GPU time starts over.
    virtual void reset_generated_gpu_ms() = 0;
    // A benchmark runs: as many generated pictures as the GPU makes, no budget.
    [[nodiscard]] virtual bool benchmark() const = 0;
    // The governors' decisions are written to the error stream.
    [[nodiscard]] virtual bool tracing() const { return false; }
    // The display model: when a picture presented at `present` will be shown. false where the platform gives no answer
    // (the slots are then the moments the pictures start).
    [[nodiscard]] virtual bool display_time(std::int64_t present, std::int64_t& shown) const {
        (void)present;
        shown = 0;
        return false;
    }
    // The display model: the newest picture shown since the last call (DisplayModel::take_shown). false: none.
    [[nodiscard]] virtual bool last_shown(ShownPicture& picture) {
        picture = {};
        return false;
    }
    // The presents ask no time and the swap chain's queue paces them: the most presents it holds ahead of the one shown
    // (Direct3D's frame latency object's maximum). 0: the presents ask their time, or no display model answers.
    [[nodiscard]] virtual unsigned present_queue() const { return 0u; }
    // Where a queue paces the presents: when a picture presented at `present` will be shown behind the presents before
    // it (DisplayModel::queue_time). false where the platform gives no answer.
    [[nodiscard]] virtual bool queue_time(std::int64_t present, std::int64_t& shown) const {
        return display_time(present, shown);
    }
    // Dynamic resolution as the renderer last drew (G2.5): the scene's share and the lowest it may take, in sixteenths
    // of a side; false while it is off (the GPU time is then the whole size's).
    [[nodiscard]] virtual bool resolution(unsigned& sixteenths, unsigned& floor) const {
        sixteenths = floor = 16u;
        return false;
    }
    // The arbiter's budget for a picture's GPU time, ms, which dynamic resolution aims at (0: none, the present rate's).
    virtual void set_resolution_budget(double budget_ms) { (void)budget_ms; }
    // The device's thermal headroom (Android's AThermal_getThermalHeadroom: 1 is where it throttles; 0: not known).
    [[nodiscard]] virtual double thermal_headroom() const { return 0.0; }
    // The same forecast ten seconds on (G10.6; 0: not known), and the headroom at which the device's light throttling
    // begins (AThermal_getThermalHeadroomThresholds, API 35; 0: not known).
    [[nodiscard]] virtual double thermal_ahead() const { return 0.0; }
    [[nodiscard]] virtual double thermal_light() const { return 0.0; }
    // The presents not ready by their slot since the last call, where the presents ask their time (PresentDepth's count);
    // false where they do not. Read for game frames presented alone (FrameSchedule::frame_alone).
    [[nodiscard]] virtual bool late_presents(unsigned& late) {
        late = 0u;
        return false;
    }
    // The ready-time figure of the renderer's own present depth, where its presents ask their time (PresentDepth::
    // ready_tight); false where they do not (the schedule reads its display lead's).
    [[nodiscard]] virtual bool ready_tight(double& share) const {
        share = 0.0;
        return false;
    }
    // The arbiter as G2.5 wrote it, acting on late pictures and on a headroom of 0.9 only (--diagnostics arbiter-late:
    // the fall-back beside G10.6's inputs, for the before measure).
    [[nodiscard]] virtual bool late_arbiter() const { return false; }
    // Android's game mode (present_clock.h g_game_mode; -1 not known), and the planted fault that reads it but leaves
    // battery's ceiling out (--diagnostics battery-ignored). G10.9.
    [[nodiscard]] virtual int game_mode() const { return -1; }
    [[nodiscard]] virtual bool battery_ignored() const { return false; }
    // The arbiter's ceiling of the resolution's share, in sixteenths (16: none), for dynamic resolution.
    virtual void set_resolution_ceiling(unsigned sixteenths) { (void)sixteenths; }
    // The old path beside the arbiter (--diagnostics old-governors): the GPU governor and the present rate's budget.
    [[nodiscard]] virtual bool old_governors() const { return false; }
};

// The playing game frame's sequence, or the one waiting for its reference.
struct ScheduleSequence {
    bool active = false;
    unsigned generated = 0;      // generated pictures it may show
    unsigned next = 0;           // generated pictures shown
    std::int64_t frame_qpc = 0;  // its reference: t = lead there (start; on locked vblanks the next vblank)
    // t of a slot at the reference (begin_waiting): 1/k on a locked clock; half a slot's share of a step on any other
    // clock with in-between pictures (`nearest`); 0 with none (no generated pictures, an unlimited rate).
    double lead = 0.0;
    // A clock the step is not locked to (144 Hz, 119.88 Hz, a variable refresh's cap off a multiple of 60): the frame
    // shows at the slot nearest t = 1, the step's edge, at most half a slot (t within the lead) from it (PW3).
    bool nearest = false;
    std::int64_t step_qpc = 0;   // the moment its frame's step began (the step clock), 0 unknown
    bool stopping = false;       // no generated pictures (FrameSchedule::start)
};

// The next picture of the playing sequence.
struct SchedulePicture {
    enum class Kind : std::uint8_t {
        None,       // nothing due yet, no sequence, or a slot at or before the sequence's reference that waits
        Generated,  // a generated picture at t
        Frame,      // the frame itself; the sequence has ended
        Begin,      // the waiting sequence's turn at this slot: the playing one is replaced (supersede) and the
                    // waiting one begins (begin_waiting); then next is asked again
    };
    Kind kind = Kind::None;
    std::int64_t slot = 0;  // the moment it shows
    double t = 0.0;
    bool flush = false;  // the frame shown at once, not on its slot
};

// The walk's times for a picture: t, the t of the picture walked before it on the same pair of frames (motion), and
// whether the temporal history starts again.
struct ScheduleWalk {
    float t = 0.0f;
    float t_prev = 0.0f;
    bool reset = false;
};

// What the schedule counts, for the present statistics.
struct ScheduleCounts {
    std::uint64_t started = 0;
    std::uint64_t superseded = 0;
    std::uint64_t late_slots = 0;    // slots a stall skipped
    std::uint64_t waited_slots = 0;  // slots up to a sequence's reference with no sequence before it to show
    std::uint64_t gpu_capped = 0;  // sequences with fewer generated pictures
    std::uint64_t cadence_drops = 0;
    std::uint64_t history_resets = 0;
    std::uint64_t history_carried = 0;
    std::uint64_t clock_steps = 0;  // the clock read back further than clock_horizon(): every moment kept moved with it
    double delay_ms_max = 0.0;  // the step clock's largest delay
};

class FrameSchedule {
public:
    FrameSchedule(ScheduleDisplay& display, std::int64_t frequency) noexcept;

    // The generated pictures per game frame the present rate asks for (interpolated_frames_per_game_frame). A change
    // starts both governors over; none leaves no slot clock.
    void configure(unsigned generated, std::int64_t now);
    [[nodiscard]] unsigned configured() const noexcept { return frames_; }

    // A game frame's list arrived: its sequence starts. `arrived`: when the game handed the list over (its thread), 0
    // unknown; `step`: its step's moment, 0 unknown; `stopping`: the render thread drains for a stop (no generated
    // pictures). With no sequence playing it begins at once; else it waits for its reference (waiting()). A sequence
    // still waiting is begun first by the caller (supersede, begin_waiting).
    void start(std::int64_t now, std::int64_t arrived, std::int64_t step, bool stopping);
    // The waiting sequence begins: the playing one has ended or was replaced (supersede).
    void begin_waiting(std::int64_t now);
    [[nodiscard]] bool waiting() const noexcept { return waiting_.active; }
    // A sequence plays or waits.
    [[nodiscard]] bool busy() const noexcept { return sequence_.active || waiting_.active; }
    // A game step's present request while interpolating, its frame shown by its sequence or alone: the cadence
    // governor's count (`asked`: when the game asked).
    void note_step(std::int64_t asked, std::uint64_t waited_total) { note_cadence(asked, waited_total); }
    // Another list has come while one waits and the playing sequence has shown nothing yet: its frame, at once, on the
    // first refresh a picture started now reaches; None where the playing one was seen (frame_owed) or none waits. Replaced instead, the
    // frame costs the GPU as much and nobody sees it; on a GPU that needs a whole step a frame the next list is in by the
    // time that walk is done, the slot of the sequence begun after it still ahead, and one after another is made and
    // thrown away (a Mali-G52 at 120 Hz: 97 of 119 sequences replaced, 10 pictures a second of 54 made).
    [[nodiscard]] SchedulePicture show_unseen(std::int64_t now);
    // The playing sequence is replaced before its frame: true when one was playing.
    bool supersede() noexcept;
    // Every sequence and pairing forgotten (a lost device).
    void forget() noexcept;

    // The picture due at `now` (all of what is left at once with `flush`); the slot clock moves past it. Begin: the
    // waiting sequence's turn (SchedulePicture::Kind).
    [[nodiscard]] SchedulePicture next(std::int64_t now, bool flush);
    // A generated picture was drawn in `spent` ticks of the render thread's own work (display_wait.h OwnWork: without its waits for the
    // display); `presented`: it reached the swap chain.
    void generated_drawn(std::uint64_t spent, bool presented) noexcept;
    // A game frame presented alone, with no sequence (no in-between pictures: a present rate of 60 and under), drawn in
    // `spent` ticks of the render thread's own work at the present rate `rate`: the arbiter counts it with the renderer's
    // late presents and judges as at every rate, so dynamic resolution's budget and the game mode's ceiling act at 60 too
    // (G10.5m: at 60 Hz, the weak devices' rate, neither ever acted, G10.9 proof 1). Its slot is the rate's period: at 30 a
    // picture has 33 ms. `game_waited`: the ticks the thread waited for the game's next list, in all since the start.
    // Where the renderer cannot say a present was late (Direct3D asks no time), the time from picture to picture says it,
    // without that wait: pictures 18 ms apart at 60 miss one slot in twelve. A game that is itself slow is no late picture.
    void frame_alone(std::int64_t now, std::uint64_t spent, std::uint64_t game_waited, double rate);
    // The presentation times lower their depth by one picture: the next slot is skipped (PresentSlots::take_skip).
    void skip_slot() noexcept;

    // The walk's times for a picture at t of `list`, whose pair begins at `before`; `cut`: the camera cut. `count`
    // counts it in the statistics. walked() records it as the picture walked last. `span`: the game steps of the pair
    // that ended at `before` over this pair's (steps left undrawn make a pair longer).
    [[nodiscard]] ScheduleWalk walk_time(const void* list, const void* before, bool cut, float t, bool count, float span = 1.0f);
    void walked(const void* list, float t) noexcept;
    void forget_walked() noexcept { shown_list_ = nullptr; }

    [[nodiscard]] const ScheduleSequence& sequence() const noexcept { return sequence_; }
    // t of the next slot in the playing sequence.
    [[nodiscard]] double slot_t() const noexcept;
    // When the next slot's picture starts: the slot less the display lead; where a queue paces the presents and holds no
    // picture before it, not before a present reaches the slot (next).
    [[nodiscard]] std::int64_t slot_due() const noexcept {
        return start_slot_ == slot_due_ ? std::max(slot_due_ - display_lead_, start_from_) : slot_due_ - display_lead_;
    }
    // The next slot: the moment its picture shows (with a display model, the refresh it is drawn for).
    [[nodiscard]] std::int64_t slot_shown() const noexcept { return slot_due_; }
    // A slot's length; 0 with no slot clock. Published as it is set (present_clock.h g_slot_period_qpc).
    [[nodiscard]] std::int64_t slot_period() const noexcept { return slot_period_; }
    // The slot period for a still picture (StillSlots), between two sequences: the last one's, in step with the settings
    // and the display as they are now. A menu opened while the display was still asked about (its presents held at the
    // proof's rate), or a limit or a monitor changed under it, kept the old period until play went on.
    [[nodiscard]] std::int64_t still_period() const;
    // An unlimited present rate: no slot clock, each picture drawn as soon as the one before is.
    [[nodiscard]] bool unbounded() const noexcept { return unbounded_; }
    [[nodiscard]] std::int64_t remaining_us(std::int64_t now) const noexcept {
        return (slot_due() - now) * 1'000'000 / frequency_;
    }
    // The display lead: from a picture's start to the refresh it is drawn for (0: no display model answers).
    [[nodiscard]] std::int64_t display_lead() const noexcept { return display_lead_; }
    // The part of the references that holds the display lead, moved toward it by the step delay's bounds.
    [[nodiscard]] std::int64_t display_delay_qpc() const noexcept { return display_delay_qpc_; }

    // The present rate with `generated` generated pictures per game frame.
    [[nodiscard]] double rate_with(unsigned generated) const;
    // The most generated pictures below `generated` that present at a lower rate: 0 when none.
    [[nodiscard]] unsigned step_down(unsigned generated) const;
    // The fewest generated pictures above `generated` that present at a higher rate: all of them when none.
    [[nodiscard]] unsigned step_up(unsigned generated) const;

    [[nodiscard]] unsigned gpu_cap() const noexcept { return old_path_ ? gpu_cap_ : arbiter_.cap; }
    [[nodiscard]] unsigned cadence_cap() const noexcept { return cadence_cap_; }
    // The arbiter's share of the slot that dynamic resolution's budget gets (1: the whole slot; down to kLeastPressure
    // when pictures come late, the render thread's time a picture is over the slot, or the device runs hot).
    [[nodiscard]] double resolution_pressure() const noexcept { return arbiter_.pressure; }
    // The pictures have missed their slots for a sustained time with the resolution at its floor: the settings say so.
    [[nodiscard]] bool target_missed() const noexcept { return arbiter_.missed; }
    [[nodiscard]] double game_fps() const noexcept { return cadence_fps_; }
    // Pictures shown when presented (ScheduleDisplay::shows_when_presented): the slots are only the soonest one may come. One
    // that starts later is drawn for the moment it starts, and the arbiter's GPU fit takes no rung of generated pictures
    // (it stops them only where not even one a step fits). The rate is then what the card makes, at any value under the
    // cap, instead of 60 times a whole number.
    [[nodiscard]] bool glides() const noexcept { return glides_; }
    [[nodiscard]] std::int64_t delay_qpc() const noexcept { return delay_qpc_; }
    [[nodiscard]] std::uint64_t serial() const noexcept { return serial_; }
    // The counts since the last take; the step delay's maximum and the counts start over.
    [[nodiscard]] ScheduleCounts take_counts() noexcept;

    // The arbiter's bounds: its window, the least share of the slot it gives resolution, the late share it acts on.
    static constexpr double kLeastPressure = 0.5;
    static constexpr double kLateShare = 0.05;
    static constexpr double kCalmShare = 0.01;
    // G10.6, the inputs that act before a miss. A window in which more than kTightPictures of the pictures used more than
    // PresentDepth::kTightShare of their room (the render thread's time against the slot; where a display lead or the
    // presents' own depth holds them, their ready times against it) lowers the resolution a step: its ninetieth
    // percentile is past three quarters of the room. A forecast ten seconds on that is above the headroom now by
    // kWarmingRise, from kWarmFrom (or the device's light threshold) on, lowers it a step before the headroom reaches
    // 0.9. The share comes back by the same trials with back-off, only from a window with neither.
    static constexpr double kTightPictures = 0.1;
    static constexpr double kWarmFrom = 0.7;
    static constexpr double kWarmingRise = 0.02;
    // The input that first lowered the resolution's share since the governors started (None: none yet).
    enum class Acted : std::uint8_t { None, Late, Hot, Tight, Warming };
    [[nodiscard]] Acted first_acted() const noexcept { return arbiter_.first; }

    // G10.9: Android's game mode as the resolution's ceiling. Battery (GameManager.GAME_MODE_BATTERY) draws at most
    // kBatteryCeiling sixteenths of each side (75%, about 56% of the pixels) for less power, whatever the GPU's time;
    // standard, performance, custom and a mode not known draw up to the whole. No rate changes with it (no 30 Hz vote).
    static constexpr int kGameModeBattery = 3;
    static constexpr unsigned kBatteryCeiling = 12u;
    [[nodiscard]] static constexpr unsigned resolution_ceiling(int game_mode, bool battery_ignored) noexcept {
        return game_mode == kGameModeBattery && !battery_ignored ? kBatteryCeiling : 16u;
    }
    // The ceiling the arbiter last gave (16: none).
    [[nodiscard]] unsigned ceiling() const noexcept { return ceiling_; }

private:
    unsigned gpu_governor(double& rate, bool stopping, std::int64_t now);
    // The arbiter (FRAME-MODEL 2.16 target 5): the generated pictures a step and dynamic resolution's budget.
    unsigned arbiter(double& rate, bool stopping, std::int64_t now);
    void judge_window(unsigned most, std::int64_t now);
    // A picture's slot: the slot clock's length, a picture alone's own period, a game step where neither is kept.
    [[nodiscard]] std::int64_t judged_slot() const noexcept;
    // The most generated pictures the display's rate takes: under variable refresh those whose 60 x (k + 1) stays
    // under the cap (floor(cap / 60) - 1, at least one; the slots stay at the cap), else all the settings ask for.
    [[nodiscard]] unsigned arbiter_most(unsigned configured) const;
    void restart_governors(std::int64_t now);
    void note_cadence(std::int64_t now, std::uint64_t waited_total);
    // The slot clock's length, kept and published to the host (g_slot_period_qpc).
    void set_slot_period(std::int64_t period) noexcept;
    // The slot period the settings and the display ask for now, before any governor's say; 0: no slots.
    [[nodiscard]] std::int64_t asked_slot_period() const;
    // The slot clock's length to count waits and skips in: a game step where none is kept (configure(0) with a sequence
    // still playing), so no wait or skip divides by a slot length of 0 (PW13).
    [[nodiscard]] std::int64_t slot_step() const noexcept {
        return slot_period_ > 0 ? slot_period_ : std::max<std::int64_t>(1, frequency_ / kGameStepsPerSecond);
    }
    // t at or past which the playing sequence shows its frame: the slot nearest t = 1 where its clock is not locked
    // (ScheduleSequence::nearest: its lead is half a slot), else t = 1 (within a thousandth, the slots' rounding).
    [[nodiscard]] double frame_edge() const noexcept {
        return sequence_.nearest ? 1.0 - sequence_.lead : 1.0 - 1e-3;
    }

    // How far back of the latest `now` a reading may be and still be the same clock: a display lead, four steps and a
    // slot (a caller's own moments, a slot or a reference, lie within it). Further back the clock stepped back.
    [[nodiscard]] std::int64_t clock_horizon() const noexcept {
        return display_lead_ + 4 * (frequency_ / kGameStepsPerSecond) + slot_step();
    }
    // Each call's `now` (start, begin_waiting, next): a clock that went back further than clock_horizon() moves every
    // moment kept by the same step, so the schedule goes on as if no time had passed across it (a sequence a second
    // ahead of now showed no picture for that second; a window, a trial or a back-off waited a second more), counted in
    // ScheduleCounts::clock_steps. A clock that went on (a sleep, a stall) is time that passed: the stall rules take it.
    void follow_clock(std::int64_t now) noexcept;
    // The playing sequence has shown nothing and its frame shows before the next sequence begins: always where it has no
    // generated pictures; with them while the GPU is behind (behind_). One frame missed after a single spike is left out,
    // so the pictures after it keep their moments.
    [[nodiscard]] bool frame_owed() const noexcept {
        return sequence_.active && sequence_.next == 0u && (sequence_.generated == 0u || behind_ != 0u);
    }
    // Every moment kept, moved by `by` ticks (follow_clock); 0, a moment's "none", stays.
    void shift_moments(std::int64_t by) noexcept;

    // t at `slot` of a sequence whose reference is `reference`.
    [[nodiscard]] double t_at(std::int64_t slot, std::int64_t reference, double lead) const noexcept;
    // The display model's answers for a sequence beginning at `now` on vblanks `vblank_period` apart: the display lead.
    [[nodiscard]] std::int64_t display_lead_for(std::int64_t now, std::int64_t vblank_period);
    // The pictures shown since the last call, to the display lead's rule.
    void observe_shown();
    [[nodiscard]] std::int64_t to_ns(std::int64_t ticks) const noexcept;

    ScheduleDisplay& display_;
    std::int64_t frequency_;
    unsigned frames_ = 0;
    ScheduleSequence sequence_{};
    ScheduleSequence waiting_{};
    std::uint64_t serial_ = 0;

    // The present slot clock: the next slot and a slot's length (on the display's vblanks when they are timed).
    std::int64_t slot_due_ = 0;
    std::int64_t last_slot_ = 0;  // the slot of the last picture given on its slot (not flushed); 0 none yet
    std::int64_t last_now_ = 0;   // the latest `now` given (follow_clock); 0 none yet
    std::int64_t slot_period_ = 0;
    std::int64_t asked_period_ = 0;  // asked_slot_period() as slot_period_ was set
    // The slot of the last sequence with no generated pictures on a display at n x 60 Hz: the frames' own clock, every
    // n-th refresh from it (P-316, begin_waiting). 0: none yet.
    std::int64_t frames_anchor_ = 0;
    // The sequences left in which an unseen frame is shown rather than replaced: set by each frame replaced unseen or
    // shown for that reason, so a GPU that needs about a step a frame keeps it and a single spike never starts it.
    static constexpr unsigned kBehindSequences = 8u;
    unsigned behind_ = 0u;
    bool unbounded_ = false;
    bool glides_ = false;  // glides(), as the sequence began
    // The most t a gliding sequence's frame is still shown at, after pictures of it: half a step past its own moment.
    static constexpr double kGlideFrameLate = 1.5;

    // The display model's lead (display_lead), its rule, and the references' part that follows it.
    std::int64_t display_lead_ = 0;
    PresentDepth display_depth_{};
    std::int64_t display_delay_qpc_ = 0;
    std::int64_t display_from_ = 0;  // the first slot drawn with the lead since it came in (observe_shown)
    std::int64_t display_least_units_ = 0;  // the lead's least at its last reading, in refreshes (display_lead_for)
    std::int64_t display_least_rose_ = 0;   // when the least last rose a refresh (it rises one a second at most)
    static constexpr std::int64_t kLeastFollowsSeconds = 1;
    std::int64_t display_least_above_ = 0;  // since when the display holds pictures longer than the least held in play (0: it does not)
    // The display lead each recent picture was drawn with, by its slot: a picture shown tells the depth it needed from
    // the lead it started with (observe_shown).
    struct DrawnLead {
        std::int64_t slot = 0;
        std::int64_t lead = 0;
    };
    std::array<DrawnLead, 16> drawn_leads_{};
    std::size_t drawn_next_ = 0;
    std::int64_t quiet_seen_ = 0;    // the latest g_pacing_quiet_qpc given to the depth
    std::int64_t lead_period_ = 0;   // the vblank period of the latest lead (another is a mode change: quiet)
    // A swap chain's queue paces the presents (present_queue, with a lead): its depth and the refresh period; 0: none.
    unsigned display_queue_ = 0;
    std::int64_t display_refresh_ = 0;
    // The slot whose start waits (next) and the moment from which a present reaches it; for that slot only.
    std::int64_t start_slot_ = 0;
    std::int64_t start_from_ = 0;
    // The last sequence locked to the vblanks with a step moment: its reference, its step's moment and the vblanks'
    // period (start keeps the next reference on its cadence); 0: none.
    std::int64_t locked_reference_ = 0;
    std::int64_t locked_step_ = 0;
    std::int64_t locked_period_ = 0;

    // The arrival clock and the step clock's delay (start): the delay follows the lists' lateness after their steps'
    // moments, at most one step.
    std::int64_t arrival_ = 0;
    std::int64_t frame_period_ = 0;
    std::int64_t delay_qpc_ = 0;
    std::int64_t late_quantile_ = 0;

    // The arbiter (arbiter, judge_window). Its window counts the slots served and those a stall skipped, and the
    // render thread's time for the generated pictures. `cap`: the generated pictures it allows; a raise is a trial,
    // kept when the trial's window keeps its slots and its own GPU reading fits, else undone with the next try twice as
    // far off (2 s to 64 s).
    // A GPU time read within `settle_until` (a second after a change, two after a fall, whose lower load lets the
    // clock fall) decides nothing (P-315).
    // No limit: kUnboundedGeneratedFrames (render_config.h), which this header does not include.
    static constexpr unsigned kNoLimit = std::numeric_limits<unsigned>::max();
    struct Arbiter {
        unsigned cap = kNoLimit;
        double pressure = 1.0;
        bool missed = false;
        std::int64_t window = 0;
        std::uint64_t slots = 0;
        std::uint64_t late = 0;
        std::uint64_t drawn = 0;
        std::uint64_t spent = 0;
        std::uint64_t tight = 0;  // pictures drawn whose render-thread time was past kTightShare of the slot
        // Pictures alone (frame_alone): the rate's period, the last one's moment and the game's wait by then, and the time this window's took
        // past their periods (below 0: under), each at most one period, as a present that asked its time is late once however late.
        std::int64_t alone_period = 0;
        std::int64_t alone_last = 0;
        std::uint64_t alone_waited = 0;
        std::int64_t alone_over = 0;
        Acted first = Acted::None;
        std::int64_t settle_until = 0;
        unsigned over = 0;  // windows in a row the GPU time at the floor did not fit
        unsigned trial_from = kNoLimit;
        std::int64_t trial_until = 0;
        std::int64_t next_try = 0;
        std::int64_t backoff_s = 2;
        std::int64_t pressure_try = 0;  // the earliest a lower pressure is tried higher again
        std::int64_t pressure_backoff_s = 2;
        bool pressure_trial = false;
        std::int64_t missed_since = 0;  // late windows at the floor since; 0: none
        std::int64_t kept_since = 0;    // calm windows since; 0: none
    };
    Arbiter arbiter_{};
    unsigned ceiling_ = 16u;  // the game mode's ceiling given to dynamic resolution (G10.9); kept across a restart
    bool old_path_ = false;

    // The GPU governor (the old path, --diagnostics old-governors).
    unsigned gpu_cap_;
    std::uint64_t gpu_cap_serial_ = 0;
    std::uint64_t gpu_checked_ = 0;
    std::int64_t gpu_warm_until_ = 0;

    // The cadence governor (note_cadence).
    unsigned cadence_cap_;
    unsigned cadence_interval_s_ = 2u;
    std::int64_t cadence_window_ = 0;
    std::int64_t cadence_last_ = 0;
    std::uint32_t cadence_misses_ = 0;  // in the window: the generated pictures'
    std::uint32_t cadence_own_ = 0;     // in the window: the game's own
    std::int64_t cadence_change_ = 0;
    std::int64_t cadence_try_ = 0;
    std::uint32_t cadence_frames_ = 0;
    std::int64_t cadence_grace_until_ = 0;  // misses after a change are not counted
    double cadence_fps_ = 0.0;
    double cadence_own_misses_ = 0.0;  // the game's own misses per second: their lowest recent rate
    std::uint64_t cadence_wait_seen_ = 0;
    std::uint64_t cadence_wait_ = 0;  // in the window
    std::uint64_t generated_spent_ = 0;
    std::uint64_t cadence_generated_seen_ = 0;
    std::uint64_t presented_total_ = 0;
    std::uint64_t cadence_presented_seen_ = 0;
    unsigned cadence_own_windows_ = 0;
    bool cadence_probe_ = false;
    unsigned cadence_probe_restore_ = 0;
    double cadence_probe_misses_ = 0.0;
    std::int64_t cadence_probe_after_ = 0;

    // The picture walked last.
    const void* shown_list_ = nullptr;
    std::uint64_t shown_serial_ = 0;
    float shown_t_ = 0.0f;

    ScheduleCounts counts_{};
};

}  // namespace galaxy::render
