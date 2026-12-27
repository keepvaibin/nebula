// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// present_slots.h: the vsync each picture asks to be shown at, and the pipeline depth.
#include "galaxy/render/present_slots.h"

#include "galaxy/game_step.h"
#include "galaxy/launch_args.h"

#include <algorithm>

namespace galaxy::render {

namespace {

// A time held in the units of an earlier call, in whole `unit`s of this one. The unit is a refresh period read again at each
// call, a few ticks apart from one call to the next (Direct3D's compositor gives 41667 and 41668 ticks at 240 Hz; Vulkan's
// present timing 4166.6 to 4169.0 us): within a 32nd of a unit above a whole number it is that number. Rounded up it rose a
// unit each time the period read a tick shorter, with no picture late (R-009: the Direct3D lead went up a refresh every few
// seconds; R-010: Vulkan's lead a refresh up from a load's end).
std::int64_t whole_units(std::int64_t ns, std::int64_t unit) noexcept {
    const std::int64_t whole = ns / unit;
    return (whole + (ns - whole * unit > unit / 32 ? 1 : 0)) * unit;
}

}  // namespace

std::int64_t PresentDepth::depth(std::int64_t initial, std::int64_t least, std::int64_t most,
                                 std::int64_t unit) noexcept {
    unit = std::max<std::int64_t>(1, unit);
    if (!depth_set_) {
        depth_set_ = true;
        depth_ns_ = initial;
    }
    // Play's depth before any window of play told a need: the latest call's `initial`, in this call's unit (R-010).
    initial_ns_ = initial;
    least = (least + unit - 1) / unit * unit;
    depth_ns_ = std::clamp(depth_ns_, least, std::max(least, most));
    const std::int64_t depth = std::max(least, whole_units(depth_ns_, unit));
    depth_ns_ = depth;
    unit_ = unit;
    most_ = std::max(least, most);
    return depth;
}

std::int64_t PresentSlots::place(const PresentClock& clock) noexcept {
    const std::int64_t period = clock.by_moment ? kGameStepNs : clock.period;
    // The depth in whole vsyncs for a picture timed by its moment, in whole present periods for a game frame.
    const std::int64_t unit = std::max<std::int64_t>(1, clock.by_moment ? clock.vsync : clock.step);
    // Four frame periods at most, and no more than the swap chain's images hold (PresentClock::images).
    std::int64_t most = 4 * period;
    if (clock.images > 1u) {
        most = std::min(most, static_cast<std::int64_t>(clock.images - 1u) * std::max<std::int64_t>(clock.step, unit));
    }
    // A2.1: play starts one period deep (at least kLeastDepthNs: the GPU's work and the compositor's latch), the least
    // input-to-photon delay; a present found late raises it (observe), up to `most`. Two periods to start held every
    // picture a whole frame longer than it needed until the windows of play brought it down.
    const std::int64_t depth = depth_.depth(period, kLeastDepthNs, most, unit);
    std::int64_t slot = 0;
    skip_ = false;
    if (clock.by_moment) {
        // The vsync nearest the moment and the depth; a vsync after the slot before it at the soonest (a lower depth),
        // unless that slot is far ahead (a clock started again).
        const std::int64_t wanted = clock.moment + depth - clock.grid;
        slot = clock.grid + (wanted + (wanted >= 0 ? unit / 2 : -unit / 2)) / unit * unit;
        if (last_slot_ != 0 && slot < last_slot_ + unit && slot > last_slot_ - 4 * period) {
            slot = last_slot_ + unit;
            // The next picture at the depth would be too soon as well: pictures a vsync apart. One fewer brings the
            // depth down a vsync.
            skip_ = clock.moment + std::max<std::int64_t>(clock.step, unit) + depth < slot + unit;
        }
        depth_used_ = slot - clock.moment;
        reference_ = clock.moment;
    } else {
        // The slot after the previous frame's (moved by a depth change), on the grid of the latest frame start; the
        // depth after that start when out of place: the first frame, after a stall, or frames ahead of it.
        const std::int64_t step = std::max<std::int64_t>(1, clock.step);
        slot = last_slot_ + step + (depth_used_ != 0 ? depth - depth_used_ : 0);
        const std::int64_t first = clock.frame_start + depth;
        if (last_slot_ == 0 || slot > first + period || slot < std::max(clock.frame_start + step, first - 2 * period + step)) {
            slot = first;
        } else {
            slot = clock.frame_start + (slot - clock.frame_start + step / 2) / step * step;
        }
        depth_used_ = depth;
        reference_ = slot - depth;
    }
    last_slot_ = slot;
    // --diagnostics pace-depth: each picture asks one unit (a vsync; a present period for a game frame) later than the depth
    // gives, a queue held one refresh deeper, the planted fault the frame timeline's refreshes row must show (G10.2). The
    // slots, the depth the clock keeps and the reference are the ones without it, and the rule reads each present's need
    // (PresentDepth::observe), which is the same at any depth asked: the rule is not moved by its own fault. (On G10.4m's
    // tablet runs it did not deepen the queue: the margin rule before G10.5 read the planted unit as room to take off.)
    if (::galaxy::diagnosing(::galaxy::kDiagnosePaceDepth)) {
        return slot + unit;
    }
    return slot;
}

void PresentDepth::observe(std::int64_t requested, std::int64_t earliest, std::int64_t actual, std::int64_t need,
                           std::int64_t step, std::int64_t half_vsync) noexcept {
    step = std::max<std::int64_t>(step, 1);
    step_ns_ = step;
    const bool quiet = quiet_at_ != 0 && actual >= quiet_at_ && actual - quiet_at_ < kQuietNs;
    if (actual > requested + half_vsync && earliest > requested + half_vsync) {
        const std::int64_t missed = earliest - requested;
        late_max_ = std::max(late_max_, missed);
        // A2.1: a miss the depth could cover counts towards a spell (one step up at a time, up to the most); one past even
        // the most is a stall, which no depth answers. From play's depth of one period a picture that needs three
        // refreshes at 60 Hz misses by two, 2 ns over two game steps: a fixed cut at two steps never counted it, and the
        // depth stayed at one refresh with every picture late.
        const std::int64_t coverable = std::max<std::int64_t>(most_, 2 * kGameStepNs) - std::min(depth_ns_, most_) + half_vsync;
        if (quiet) {
            ++quiet_late_;
        } else if (missed <= coverable) {
            ++window_late_;
            ++late_;
        }
    }
    if (!quiet && need > 0 && need - depth_ns_ <= 2 * kGameStepNs) {
        if (need > need_top_) {
            need_second_ = need_top_;
            need_top_ = need;
        } else if (need > need_second_) {
            need_second_ = need;
        }
        ++window_needs_;
        // The ready time against the room the depth leaves (G10.6): a picture close to its slot, which the arbiter answers
        // before it is late, by resolution. G10.14: the GPU's time past kTightShare of the room the depth leaves it (the
        // depth less the need's other part: the CPU's and the compositor's, which no resolution moves). Against the whole
        // depth (where no GPU time is told, or --diagnostics tight-whole) a 60 Hz need of two refreshes is mostly that
        // other part: the tablet's needs in clean play were 0.84 to 0.93 of the depth, every window tight, the
        // resolution's pressure held at its least with no picture late.
        if (depth_ns_ > 0) {
            ++window_counted_;
            const bool whole = gpu_ns_ <= 0 || ::galaxy::diagnosing(::galaxy::kDiagnoseTightWhole);
            const double used = static_cast<double>(whole ? need : gpu_ns_);
            const double room = static_cast<double>(whole ? depth_ns_ : depth_ns_ - (need - gpu_ns_));
            if (used > kTightShare * room) ++window_tight_;
        }
    }
    // Windows by the presents' shown times: a second of them at any rate. A gap of more than two windows (a stall, the
    // app out of sight) counts as two.
    if (window_start_ == 0 || actual < window_start_) {
        window_start_ = actual;
        return;
    }
    const std::int64_t window_ns = std::min(actual - window_start_, 2 * kWindowNs);
    if (window_ns < kWindowNs) {
        return;
    }
    if (window_needs_ != 0u) {
        const std::int64_t figure = window_needs_ >= 2u ? need_second_ : need_top_;
        if (load_) {
            load_now_ = std::max(load_now_, figure);
        } else if (!window_loaded_) {  // a window a load ended in sizes neither the load nor play
            recent_[recent_next_] = figure;
            recent_next_ = (recent_next_ + 1u) % recent_.size();
            play_figure_max_ = std::max(play_figure_max_, figure);
        }
    }
    if (move_) {
        const std::int64_t wanted = target();
        if (wanted > 0) {
            depth_ns_ = most_ > 0 ? std::min(wanted, most_) : wanted;
        }
        late_windows_ = 0u;
        play_windows_ = 0u;
        unreached_ = false;
        unreached_steps_ = 0u;
    } else {
        // In play (brief AD: the depth holds there): one step of a unit for a lasting spell, one reported event. Up after
        // kSpellLate of the last kSpellWindows windows had two or more late presents; down after kRecentWindows windows
        // with none such whose needs (the target) ask a lower depth. At the most a step up is no step.
        late_windows_ = ((late_windows_ << 1u) | (window_late_ >= 2u ? 1u : 0u)) & ((1u << kSpellWindows) - 1u);
        ++play_windows_;
        const std::int64_t unit = unit_ > 0 ? unit_ : step;
        unsigned spell = 0u;
        for (unsigned bits = late_windows_; bits != 0u; bits &= bits - 1u) ++spell;
        if (spell >= kSpellLate) {
            const std::int64_t up = depth_ns_ + unit;
            const std::int64_t held = most_ > 0 ? std::min(up, std::max(most_, depth_ns_)) : up;
            late_windows_ = 0u;
            play_windows_ = 0u;
            if (held > depth_ns_) {
                depth_ns_ = held;
                ++steps_in_play_;
                unreached_steps_ += unreached_ ? 1u : 0u;
            }
            unreached_ = false;
        } else if (late_windows_ == 0u && play_windows_ >= kRecentWindows && unreached_steps_ < 2u) {
            const std::int64_t wanted = target();
            if (wanted > 0 && wanted < depth_ns_) {
                depth_ns_ -= unit;
                play_windows_ = 0u;
                ++steps_in_play_;
            }
        }
    }
    if (depth_ns_ > 2 * kGameStepNs + step / 2) {
        deep_ns_ += window_ns;
    }
    tight_share_ = window_counted_ != 0u ? static_cast<double>(window_tight_) / static_cast<double>(window_counted_) : 0.0;
    window_start_ = actual;
    window_loaded_ = load_;
    window_late_ = 0u;
    window_needs_ = 0u;
    window_counted_ = 0u;
    window_tight_ = 0u;
    need_top_ = 0;
    need_second_ = 0;
}

std::int64_t PresentDepth::target() const noexcept {
    std::int64_t worst = 0;
    for (const std::int64_t figure : recent_) worst = std::max(worst, figure);
    if (load_) {
        worst = std::max(worst, load_now_);
        for (const std::int64_t figure : loads_) worst = std::max(worst, figure);
    }
    const std::int64_t unit = unit_ > 0 ? unit_ : step_ns_;
    if (worst <= 0 || unit <= 0) {
        return 0;
    }
    return (worst + kGuardNs + unit - 1) / unit * unit;
}

void PresentDepth::lower(std::int64_t by) noexcept {
    depth_ns_ -= by;
    const auto down = [by](std::int64_t& figure) { figure = figure > by ? figure - by : 0; };
    for (std::int64_t& figure : recent_) down(figure);
    for (std::int64_t& figure : loads_) down(figure);
    down(load_now_);
}

void PresentDepth::allow(bool move, bool load) noexcept {
    const bool ended = load_ && !load;
    if (ended && load_now_ > 0) {
        loads_[loads_next_] = load_now_;
        loads_next_ = (loads_next_ + 1u) % loads_.size();
    }
    if (ended) {
        load_now_ = 0;
    }
    move_ = move;
    load_ = load;
    window_loaded_ = window_loaded_ || load;
    // A load's end: play's target at once, while the screen is still covered (a load ends under a closed wipe, which can
    // open before the next window ends).
    if (ended) {
        to_play_target();
    }
}

void PresentDepth::to_play_target() noexcept {
    if (!depth_set_) {
        return;
    }
    const std::int64_t wanted = target();
    const std::int64_t unit = unit_ > 0 ? unit_ : step_ns_;
    // No window of play told a need yet (the boot's load comes first): play's depth before any, the latest depth()'s
    // `initial` in whole units. R-010: the first call's, rounded up in a unit read 500 ns shorter at the load's end (4167300
    // in 4166800 ns), was two refreshes where it was one: Vulkan's lead rose a refresh at the boot load's end and came down
    // in play about 25 s later, a 4.17 ms jump.
    const std::int64_t to = wanted > 0 ? wanted : unit > 0 ? whole_units(initial_ns_, unit) : initial_ns_;
    depth_ns_ = most_ > 0 ? std::min(to, most_) : to;
    late_windows_ = 0u;
    play_windows_ = 0u;
    unreached_ = false;
    unreached_steps_ = 0u;
}

unsigned PresentSlots::queued(const std::int64_t* slots, const std::uint32_t* ids, std::size_t count, std::uint32_t self,
                              std::int64_t next, std::int64_t& first) noexcept {
    unsigned waiting = 0u;
    first = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (ids[i] == 0u || ids[i] == self || slots[i] < next) {
            continue;
        }
        ++waiting;
        first = first == 0 ? slots[i] : std::min(first, slots[i]);
    }
    return waiting;
}

}  // namespace galaxy::render
