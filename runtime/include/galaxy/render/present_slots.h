// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Presentation times (VK_GOOGLE_display_timing on Android), as Swappy paces: the vsync each picture asks to be shown
// at, and the pipeline depth the past presentation times set. renderer_vk.cpp presents by it; present_slots_tests.cpp
// drives it with simulated displays at many refresh rates.
//
// A picture with a moment (an interpolated picture: RenderCore's slot, a vblank, at any refresh rate) is asked for at
// the vsync a pipeline depth after that moment: it shows its moment a constant time later, so the motion stays even
// whatever slots the renderer skipped. A game frame (no interpolation) gets the present slot after the previous
// frame's on the game's frame grid (host_window::present_grid), a pipeline depth after the latest frame start. A
// picture not ready by its slot is shown at the next vsync; the slots after it keep their places.

#include "galaxy/game_step.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace galaxy::render {

// What a swap chain keeps of the pictures presented to it. Every renderer names its own (swap_queue()) and follows the
// two rules below from it; present_slots_tests.cpp shows each on a simulated display.
enum class SwapQueue : std::uint8_t {
    EveryPicture,   // every picture is shown, in order, each from a refresh on (FIFO: VSync)
    NewestPicture,  // one picture waits and the next present replaces it; shown whole from a refresh on (MAILBOX: VSync
                    // off where the surface cannot tear, as on Android)
    Tearing,        // shown at once, part way down a refresh (IMMEDIATE, ALLOW_TEARING: VSync off)
};

// Presentation times (a slot each picture waits for) only where the queue keeps every picture. Where it keeps the newest
// alone, a picture waiting for a slot ahead is replaced by the next present: pictures thrown away, the depth raised for
// the misses, more thrown away, down to a few shown a second and pauses of seconds.
[[nodiscard]] constexpr bool presents_timed(SwapQueue queue) noexcept {
    return queue == SwapQueue::EveryPicture;
}

// Android, VSync off: its surfaces do not tear, so the swap chain is MAILBOX, whose presents ask no time, and each
// picture shows at whatever refresh follows its present: with the render thread waking a few milliseconds early or late,
// one game frame stayed one refresh and the next three. At the game's own rate (`max_fps` up to the step rate) such a
// swap chain is made FIFO instead and each picture asks its slot (`slot_timing`: the device takes a present's time, by
// either extension). Not for in-between pictures or an unlimited rate, where MAILBOX's newest picture is the point, nor
// on a display slower than the game (a battery saver's 30 or 48 Hz), where a FIFO queue would hold the game back.
// `refresh_hz` 0: not known yet.
[[nodiscard]] constexpr bool queues_own_frames(bool vsync, double max_fps, bool slot_timing, double refresh_hz) noexcept {
    return !vsync && slot_timing && galaxy::own_frame_rate(max_fps) &&
           (refresh_hz <= 1.0 || refresh_hz >= galaxy::kGameStepRate - 1.0);
}

// Interpolated pictures on the display's refreshes wherever every picture shows whole from a refresh on. A slot clock
// of its own beats against the refreshes there: two pictures in one refresh (one never seen), then a refresh shown
// twice, over and over. Only a tearing queue shows a picture between refreshes, so only there is a clock of its own
// worth anything.
[[nodiscard]] constexpr bool pictures_on_refreshes(SwapQueue queue) noexcept {
    return queue != SwapQueue::Tearing;
}

// A DXGI flip-model swap chain's queue: VSync keeps every picture; VSync off tears only where the chain was made with
// ALLOW_TEARING (and presents with it); without it a present of sync interval 0 replaces the picture waiting and is shown
// whole from a refresh on, as MAILBOX is.
[[nodiscard]] constexpr SwapQueue dxgi_swap_queue(bool vsync, bool tearing_allowed) noexcept {
    return vsync ? SwapQueue::EveryPicture : tearing_allowed ? SwapQueue::Tearing : SwapQueue::NewestPicture;
}

// What a present is timed by, every time on CLOCK_MONOTONIC nanoseconds.
struct PresentClock {
    bool by_moment = false;        // `moment` given: a picture timed by its moment on the vsync grid
    std::int64_t moment = 0;       // the moment the picture shows
    std::int64_t grid = 0;         // a vblank of the display
    std::int64_t vsync = 0;        // the display's vsync interval
    std::int64_t frame_start = 0;  // a game frame: the latest frame start on the game's frame grid
    std::int64_t period = 0;       // the game's frame period
    std::int64_t step = 0;         // one present period (1 s / the present rate)
    // The swap chain's images (0: not known). The depth is at most images - 1 present periods: at a depth of d periods a
    // picture is drawn while d - 1 wait for their slots and one is on the display, so a deeper one finds no image free and
    // its render thread waits for the display, which counts in its need and asks a depth deeper still (G10.5's 120 Hz
    // tablet run: 5 images, a picture each refresh, the depth held at 6 refreshes, a fifth of the pictures never shown).
    std::uint32_t images = 0;
};

// The depth from a picture's moment to the refresh asked for it, set by past presentations (observe): PresentSlots' and
// the frame schedule's display lead (frame_schedule.h, a display model's platforms). Every time in nanoseconds.
// Where the presents ask no time (Direct3D's flip model) the swap chain's queue paces them: a picture is shown at the
// first refresh after its present that the one before it leaves free, so the depth is at most the queue's depth (the
// frame latency object's maximum) in refreshes above the least. A picture started earlier waits for the queue on the
// render thread past the next picture's start, and nothing holds a picture to its refresh: a lateness is the picture's
// own (FrameSchedule::display_lead_for).
//
// The rule (G10.5, brief AD: the depth is fixed in play and changes only where no motion is on screen to follow). Each
// present tells the depth it needed: from its moment to the latest time the compositor would still have shown it at its
// refresh (when it was ready, the compositor's latch and the display's hold), the same whatever depth it asked with, so
// it says what a lower depth would have given (the margin a present had says only how far it was from the depth it
// asked). A window's figure is the need all its presents but one were within (the second largest: a depth under it
// would have left two late, which raises it). The depth the ready times ask for (target) is the least whole unit at or
// above the largest figure of the last 8 windows that were not a load's (8 s: a burst in play leaves it 8 s after it
// ended), with a 1 ms guard. While a scene loads the target also holds that load's windows and the worst of the last four
// loads, so a load starts at the depth loads needed; when the load ends the target is play's again at once (G10.5m: a
// load's figures in every later target held 60 Hz at three refreshes from the first scene load to the run's end, 140 to
// 302 s of each 300 s). It moves to that target only while moving is allowed (allow: a closed wipe, a scene loading, a
// game that does not tell), at each window's end and at a load's end, down as well as up. In play it holds, but for a
// lasting late spell and a clean one, each one step of a unit and one reported event (steps_in_play): up after three of
// the last four windows had two or more presents not ready by their slot (a planted 20 ms every 2 s, half the windows,
// is the fault the pace checks refuse, not a depth to hide it in), down after kRecentWindows windows with none such
// whose needs ask a lower depth. A depth above two game steps (three refreshes at 60 Hz) is a fault state, each second
// there counted (take_deep_ns).
class PresentDepth {
public:
    // The guard above the ready times (the card's "plus a 1 ms guard").
    static constexpr std::int64_t kGuardNs = 1'000'000;
    // How long after a mode change or a stage load (quiet) late presents count for nothing.
    static constexpr std::int64_t kQuietNs = 2'000'000'000;

    // The depth in whole `unit`s, at least `least` and at most `most` (both rounded up to whole units): `initial` at the
    // first call, then what observe() left. observe() holds the depth it sets within the latest call's `most` as well, so
    // a step up at the most is no step (and no event) and a target above it is no time spent deeper.
    [[nodiscard]] std::int64_t depth(std::int64_t initial, std::int64_t least, std::int64_t most,
                                     std::int64_t unit) noexcept;
    // A past presentation of a timed present: the slot it asked for, the earliest it could have been shown
    // (earliestPresentTime), when it was (actualPresentTime), the depth it needed (above), and its present period. A
    // present not ready by its slot (shown later than asked and not earlier possible, by less than two game steps: a
    // longer wait is a stall, not the device's pace) is late; a need more than two game steps above the depth is a
    // stall's and sizes nothing. Windows of a second of presents by their shown times, so the same at every rate.
    void observe(std::int64_t requested, std::int64_t earliest, std::int64_t actual, std::int64_t need,
                 std::int64_t step, std::int64_t half_vsync) noexcept;
    // A mode change (a refresh-rate change) or a stage load at `at`: the presents shown in the kQuietNs after it neither
    // count late for the step up nor size the target (they still count in quiet_late, and as misses where the renderer
    // counts them).
    void quiet(std::int64_t at) noexcept { quiet_at_ = at; }
    // A slot left empty: no present made at its start could reach it any more (a queue paces the presents, FrameSchedule::
    // next moves on to a later slot, and no picture comes late to tell). It counts as a late present for the step up in
    // play. The ready times do not show what it lacked (the card's work past them): a depth such slots raised comes down
    // after eight clean seconds as any (a spell of hitches), and where they raise it a second time it stays until the
    // screen is next covered, not down and up again every eleven seconds.
    void unreached() noexcept {
        ++window_late_;
        unreached_ = true;
    }
    // The least rose in play (FrameSchedule::display_lead_for): the slots lost before were for want of it, and no step up
    // answers them a second time.
    void least_rose() noexcept {
        late_windows_ = 0u;
        window_late_ = 0u;
        unreached_ = false;
    }
    // The depth lower by `by`, and every need it holds (the next depth() keeps it at its least at the least): a least
    // that fell takes the depth above it down with it.
    void lower(std::int64_t by) noexcept;
    // Whether the depth may move to its target now (`move`), and whether a load is in progress (`load`: its windows' worst
    // is kept as one of the last four loads when it ends). Both by default as a game that does not tell: moving, no load.
    void allow(bool move, bool load) noexcept;
    // The depth the ready times ask for (above); 0 before any present told its need.
    [[nodiscard]] std::int64_t target() const noexcept;
    // The steps up and down in play since the last call (each a reported event).
    [[nodiscard]] unsigned take_steps_in_play() noexcept { return take(steps_in_play_); }
    // The largest window figure of play (not a load's) since the last call: what the depth in play is sized by, for the log.
    [[nodiscard]] std::int64_t take_play_figure_max() noexcept { return take(play_figure_max_); }
    // The presents not ready by their slot outside the quiet times since the last call (the arbiter's at 60, frame_alone).
    [[nodiscard]] unsigned take_late() noexcept { return take(late_); }
    // The presents late within kQuietNs of a mode change or a stage load since the last call (named misses).
    [[nodiscard]] unsigned take_quiet_late() noexcept { return take(quiet_late_); }
    // The time spent at a depth above two game steps since the last call (a named miss each second).
    [[nodiscard]] std::int64_t take_deep_ns() noexcept { return take(deep_ns_); }
    // The most a late present missed its slot by since the last call.
    [[nodiscard]] std::int64_t take_late_max() noexcept { return take(late_max_); }
    // The scene's GPU time a picture (the renderer's running average; 0 not known), given with each read of past
    // presents: the tight figure's part (G10.14).
    void gpu(std::int64_t ns) noexcept { gpu_ns_ = ns; }
    // The ready-time figure the arbiter reads (G10.6, frame_schedule.h FrameSchedule::judge_window): the share of the last
    // whole window's presents whose GPU time was past kTightShare of the room the depth in effect left it (G10.14; the
    // need against the whole depth where no GPU time is told or with --diagnostics tight-whole; 0 before a window ended). Above
    // FrameSchedule::kTightPictures the window's ninetieth percentile of the ready times used more than three quarters of the room.
    static constexpr double kTightShare = 0.75;
    [[nodiscard]] double ready_tight() const noexcept { return tight_share_; }

private:
    template <class T>
    static T take(T& value) noexcept {
        const T was = value;
        value = T{};
        return was;
    }
    static constexpr std::int64_t kWindowNs = 1'000'000'000;
    static constexpr std::size_t kRecentWindows = 8;
    static constexpr std::size_t kLoadsKept = 4;
    // A lasting late spell: this many of the last kSpellWindows windows with two or more late presents.
    static constexpr unsigned kSpellWindows = 4u;
    static constexpr unsigned kSpellLate = 3u;
    void to_play_target() noexcept;
    bool depth_set_ = false;       // depth_ns_ holds a depth (`initial` at the first call)
    std::int64_t initial_ns_ = 0;  // the latest call's `initial`: play's depth before play told a need
    std::int64_t depth_ns_ = 0;    // the depth wanted, in whole units (vsyncs or present periods)
    std::int64_t unit_ = 0;        // the unit of the latest depth()
    std::int64_t most_ = 0;        // the most of the latest depth() (0: none yet)
    std::int64_t step_ns_ = 0;     // the present period of the latest observe()
    std::int64_t window_start_ = 0;  // the first shown time of the window (0: none yet)
    unsigned window_late_ = 0;
    unsigned window_needs_ = 0;    // the needs the window holds, and its two largest
    std::int64_t need_top_ = 0;
    std::int64_t need_second_ = 0;
    unsigned window_counted_ = 0;  // the window's needs read against a depth, and those past kTightShare of it
    unsigned window_tight_ = 0;
    std::int64_t gpu_ns_ = 0;
    double tight_share_ = 0.0;
    std::array<std::int64_t, kRecentWindows> recent_{};  // the last figures of windows not a load's (0: none)
    std::size_t recent_next_ = 0;
    std::int64_t load_now_ = 0;                          // the worst figure of the load in progress
    std::array<std::int64_t, kLoadsKept> loads_{};       // the worst figure of each of the last loads
    std::size_t loads_next_ = 0;
    bool move_ = true;
    bool load_ = false;
    bool window_loaded_ = false;    // a load was in progress in this window (its figure is not play's)
    unsigned late_windows_ = 0u;   // the last kSpellWindows windows in play, a bit each: two or more late (newest lowest)
    unsigned play_windows_ = 0u;    // windows in play since play began or the depth last stepped there
    bool unreached_ = false;        // a slot was left empty (unreached) since play began or the depth last stepped there
    unsigned unreached_steps_ = 0u;  // the steps up in play for such slots: after a second none down until the depth may move
    std::int64_t play_figure_max_ = 0;
    unsigned late_ = 0u;
    std::int64_t quiet_at_ = 0;
    unsigned steps_in_play_ = 0;
    unsigned quiet_late_ = 0;
    std::int64_t deep_ns_ = 0;
    std::int64_t late_max_ = 0;
};

class PresentSlots {
public:
    // The pipeline depth's bounds: at least the GPU's work and the compositor's latch, at most four frame periods.
    static constexpr std::int64_t kLeastDepthNs = 12'000'000;
    // The time a present asks for (VkPresentTimeGOOGLE::desiredPresentTime) to be shown at `slot`: a picture is shown at
    // the first refresh at or after it, so half a refresh before the slot, and never more than half a 120 Hz one: the
    // refresh stated when it was asked may not be the one in use when it is shown (a panel that goes from 120 to 60 Hz
    // and back), and 8.3 ms before a slot was the refresh before it at 120 Hz.
    static constexpr std::int64_t kAskAheadNs = 4'166'667;
    [[nodiscard]] static constexpr std::int64_t asked_time(std::int64_t slot, std::int64_t vsync) noexcept {
        return slot - (vsync / 2 < kAskAheadNs ? vsync / 2 : kAskAheadNs);
    }

    // The slot (the vsync the picture asks to show at) of the next present.
    [[nodiscard]] std::int64_t place(const PresentClock& clock) noexcept;
    // A present not timed: the next timed one starts its slots again.
    void reset() noexcept {
        last_slot_ = 0;
        skip_ = false;
    }
    // A picture timed by its moment never shares or precedes the vsync of the one before it, so a lower depth comes in
    // a vsync at a time. Where pictures are a vsync apart that needs one picture fewer: true once when the renderer is
    // to skip its next slot (RenderCore), so the picture after it shows a vsync after this one, a vsync sooner after
    // its moment. Only the latest place() sets it.
    [[nodiscard]] bool take_skip() noexcept {
        const bool skip = skip_;
        skip_ = false;
        return skip;
    }

    // A past presentation of a timed present (PresentDepth::observe): the depth, down to kLeastDepthNs at the least. The
    // need of a present whose platform tells how early it was ready for its earliest refresh (presentMargin) is
    // need_of(earliestPresentTime, margin, its reference()).
    void observe(std::int64_t requested, std::int64_t earliest, std::int64_t actual, std::int64_t need,
                 std::int64_t step, std::int64_t half_vsync) noexcept {
        depth_.observe(requested, earliest, actual, need, step, half_vsync);
    }
    // The depth a present needed: from its reference to the latest moment it could have been ready and still shown at
    // `earliest`, the compositor's latch included. VK_GOOGLE_display_timing counts presentMargin against the earliest
    // refresh it could have been shown at (Android's loader moves earliestPresentTime back a refresh at a time and takes
    // the refresh off the margin each time), so the two together are the same however much later it was shown; with the
    // shown refresh in place of the earliest a present on time with room would need the depth it asked.
    [[nodiscard]] static constexpr std::int64_t need_of(std::int64_t earliest, std::int64_t margin,
                                                        std::int64_t reference) noexcept {
        return earliest - margin - reference;
    }
    // The depth's moments (PresentDepth::allow, quiet).
    void allow(bool move, bool load) noexcept { depth_.allow(move, load); }
    void quiet(std::int64_t at) noexcept { depth_.quiet(at); }

    // The time from the latest picture's moment (or frame start) to its slot.
    [[nodiscard]] std::int64_t depth_used() const noexcept { return depth_used_; }
    // The moment the latest place() counted its depth from: the picture's moment, or for a game frame its slot less the
    // depth (the pace-depth plant's later asking not included).
    [[nodiscard]] std::int64_t reference() const noexcept { return reference_; }
    // The depth's reports since the last call (PresentDepth).
    [[nodiscard]] std::int64_t take_late_max() noexcept { return depth_.take_late_max(); }
    [[nodiscard]] unsigned take_steps_in_play() noexcept { return depth_.take_steps_in_play(); }
    [[nodiscard]] unsigned take_quiet_late() noexcept { return depth_.take_quiet_late(); }
    [[nodiscard]] std::int64_t take_deep_ns() noexcept { return depth_.take_deep_ns(); }
    [[nodiscard]] std::int64_t take_play_figure_max() noexcept { return depth_.take_play_figure_max(); }
    [[nodiscard]] unsigned take_late() noexcept { return depth_.take_late(); }
    [[nodiscard]] std::int64_t target() const noexcept { return depth_.target(); }
    // The ready-time figure (PresentDepth::ready_tight), and the scene's GPU time it takes (PresentDepth::gpu).
    [[nodiscard]] double ready_tight() const noexcept { return depth_.ready_tight(); }
    void gpu(std::int64_t ns) noexcept { depth_.gpu(ns); }

    // The queue the display holds (G10.7's variant queue-two, a diagnostics value): the presents made whose asked slot is
    // at the next refresh or later are still waiting for the display. A present waits while kQueueBound of them are, so
    // the queue never holds more than kQueueBound with it. The game's own present log is the account: the platform's past
    // timings come 5 or more pictures late.
    static constexpr unsigned kQueueBound = 2u;
    // The next refresh at or after `now` on the display's grid (a vblank and the period); `now` where the period is 0.
    [[nodiscard]] static constexpr std::int64_t next_refresh(std::int64_t now, std::int64_t vblank,
                                                             std::int64_t period) noexcept {
        if (period <= 0) {
            return now;
        }
        const std::int64_t since = now - vblank;
        const std::int64_t whole = since <= 0 ? -((-since) / period) : (since + period - 1) / period;
        return vblank + whole * period;
    }
    // The waiting presents among `count` asked slots by present id (an id of 0: none), leaving out `self`, against the
    // next refresh; `first` the earliest of their slots (0 when none waits).
    [[nodiscard]] static unsigned queued(const std::int64_t* slots, const std::uint32_t* ids, std::size_t count,
                                         std::uint32_t self, std::int64_t next, std::int64_t& first) noexcept;

private:
    PresentDepth depth_;  // two frame periods at the first present
    bool skip_ = false;
    std::int64_t depth_used_ = 0;  // see depth_used (0: no slot yet)
    std::int64_t reference_ = 0;   // see reference
    std::int64_t last_slot_ = 0;
};

}  // namespace galaxy::render
