// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/frame_schedule.h"

#include "galaxy/game_step.h"
#include "galaxy/render/frame_interpolation.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/render_config.h"
#include "galaxy/step_lock.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <utility>

namespace galaxy::render {

std::int64_t vblanks_per_slot(double refresh, double rate) {
    std::int64_t slot = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(refresh / rate - 0.02)));
    if (refresh / static_cast<double>(slot) < kGameStepRate + 1.0) {
        slot = std::max<std::int64_t>(1, static_cast<std::int64_t>(refresh / (kGameStepRate + 1.0)));
    }
    return slot;
}

namespace {

// The first tick of a clock (`origin`, every `period`) at or after `moment`.
// The present rate asked, floored above the game's rate (61 a second): a rate that is not a number (a corrupt setting)
// takes the floor, never NaN pictures or a slot clock of 0; +infinity stays (no limit).
double floored_rate(double asked) noexcept {
    return std::isnan(asked) ? kGameStepRate + 1.0 : std::max(kGameStepRate + 1.0, asked);
}

std::int64_t first_tick_from(std::int64_t origin, std::int64_t period, std::int64_t moment) {
    const std::int64_t from = moment - origin;
    const std::int64_t ticks = from >= 0 ? (from + period - 1) / period : -(-from / period);
    return origin + ticks * period;
}

}  // namespace

std::int64_t slots_per_step(double rate) {
    if (!std::isfinite(rate)) {
        return 0;
    }
    const std::int64_t slots = std::llround(rate / kGameStepRate);
    if (slots < 1) {
        return 0;
    }
    const double whole = static_cast<double>(slots) * kGameStepRate;
    return std::abs(rate - whole) * static_cast<double>(kStepLockNear) <= whole ? slots : 0;
}

std::int64_t DisplayModel::first_after(std::int64_t moment) const noexcept {
    const std::int64_t from = moment - refresh_;
    const std::int64_t whole = from >= 0 ? from / period_ : -((-from + period_ - 1) / period_);
    return refresh_ + (whole + 1) * period_;
}

void DisplayModel::presented(std::uint64_t id, std::int64_t slot, std::int64_t ready, std::int64_t call,
                             bool asked) noexcept {
    if (id <= last_id_) {
        reset();  // a new swap chain counts its presents from the start
    }
    last_id_ = id;
    presents_[next_] = {id, slot, ready, call, 0, asked && slot != 0};
    next_ = (next_ + 1u) % presents_.size();
}

void DisplayModel::displayed(std::uint64_t id, std::int64_t shown, std::int64_t period) noexcept {
    if (period <= 0 || id <= last_displayed_) {
        return;  // no present shown since the last report
    }
    if (period_ != 0 && period != period_) {
        held_ = -1;  // another display mode: learnt again
        window_held_ = -1;
    }
    last_displayed_ = id;
    refresh_ = shown;
    period_ = period;
    Present* present = nullptr;
    const Present* before = nullptr;
    for (Present& p : presents_) {
        if (p.id == id) {
            present = &p;
        } else if (p.id + 1u == id) {
            before = &p;
        }
    }
    if (present == nullptr) {
        return;
    }
    present->shown = shown;
    // The refreshes it was held past the first after its call: the compositor's, and a GPU late for that refresh. The
    // least over a window is the display's own. A present that asked for a refresh later than the model's for its call
    // and was shown at it was held by its own time: it tells no more than that it was in time. A present made while
    // the one before it still waited for a refresh it could have reached itself (a flip queue's order, not unknown) was
    // held by that one as much as by the display: it tells only that the display holds it no longer, so it counts
    // where it says less than the model knows (a queue kept full by the presents themselves would otherwise read as
    // the display's own hold, and a lead built on it keeps the queue full).
    const std::int64_t after = shown - present->call;
    const std::int64_t held = after <= 0 ? 0 : (after + period - 1) / period - 1;
    const bool queued = before == nullptr || before->shown == 0 ||
                        before->shown >= first_after(present->call) - period / 2;
    const bool late = present->slot != 0 && shown > present->slot + period / 2;
    const bool own = (!present->asked || late ||
                      present->slot <= first_after(present->call) + std::max<std::int64_t>(held_, 0) * period) &&
                     (!queued || late || held_ < 0 || held < held_);
    // A present held more than kStallHeld refreshes was held by a stall (its GPU work late behind a load, the system), not
    // by the display: no compositor holds a picture that long. R-009: at the boot's load every present Vulkan reported
    // for a second was shown 15 refreshes after its call; that second's least became the display's hold and the lead
    // went to 15 and 16 refreshes. Like the depth's own windows (PresentDepth::observe), a stall says nothing of the pace.
    if (own && held <= kStallHeld) {
        window_held_ = window_held_ < 0 ? held : std::min(window_held_, held);
        if (held_ < 0 || window_start_ == 0) {
            held_ = held;
            window_start_ = shown;
        }
    }
    if (held_ >= 0 && frequency_ > 0 && shown - window_start_ >= frequency_) {
        if (window_held_ >= 0) {
            held_ = window_held_;
        }
        window_held_ = -1;
        window_start_ = shown;
    }
    if (present->slot == 0 || held_ < 0) {
        return;
    }
    shown_.slot = present->slot;
    shown_.earliest = first_after(present->ready) + held_ * period;
    shown_.shown = shown;
    // A present reaches the refresh `held` after the first after it: the last that reaches the slot is made before the
    // refresh `held` before it.
    shown_.margin = present->slot - held_ * period - present->ready;
    shown_.period = period;
    fresh_ = true;
}

bool DisplayModel::display_time(std::int64_t present, std::int64_t& shown) const noexcept {
    shown = 0;
    if (held_ < 0 || period_ <= 0 || (frequency_ > 0 && present - refresh_ > frequency_)) {
        return false;
    }
    shown = first_after(present) + held_ * period_;
    return true;
}

bool DisplayModel::queue_time(std::int64_t present, std::int64_t& shown) const noexcept {
    if (!display_time(present, shown)) {
        return false;
    }
    // A present made now is shown a refresh after the newest before it at the soonest. The newest is shown at the first
    // refresh after its call and the display's hold, or a refresh after the one before it, whichever is later: the
    // queue's order, from the newest present the display reported shown (a picture late for its refresh delays every
    // present queued behind it, which the frame latency object lets go a refresh before the one ahead is shown).
    const std::uint64_t from = std::max(last_displayed_, last_id_ > presents_.size() ? last_id_ - presents_.size() + 1u
                                                                                     : std::uint64_t{1});
    std::int64_t due = 0;
    for (std::uint64_t id = from; id != 0u && id <= last_id_; ++id) {
        const Present* queued = nullptr;
        for (const Present& p : presents_) {
            if (p.id == id) queued = &p;
        }
        if (queued == nullptr) {
            due = 0;
        } else if (queued->shown != 0) {
            due = queued->shown;
        } else {
            const std::int64_t own = first_after(queued->call) + held_ * period_;
            due = due == 0 ? own : std::max(own, due + period_);
        }
    }
    if (due != 0) {
        shown = std::max(shown, due + period_);
    }
    return true;
}

bool DisplayModel::take_shown(ShownPicture& picture) noexcept {
    if (!fresh_) {
        return false;
    }
    picture = shown_;
    fresh_ = false;
    return true;
}

FrameSchedule::FrameSchedule(ScheduleDisplay& display, std::int64_t frequency) noexcept
    : display_(display), frequency_(std::max<std::int64_t>(1, frequency)), gpu_cap_(kUnboundedGeneratedFrames), cadence_cap_(kUnboundedGeneratedFrames) {}

void FrameSchedule::configure(unsigned generated, std::int64_t now) {
    if (generated == frames_) {
        return;
    }
    frames_ = generated;
    restart_governors(now);
    if (generated == 0u) {
        // No slot clock left (RenderCore's overlay presents keep the game's own rate).
        set_slot_period(0);
        unbounded_ = false;
    }
}

void FrameSchedule::set_slot_period(std::int64_t period) noexcept {
    slot_period_ = period;
    g_slot_period_qpc.store(period, std::memory_order_relaxed);
}

std::int64_t FrameSchedule::asked_slot_period() const {
    const ScheduleSettings settings = display_.settings();
    double cap = 0.0;
    const bool variable = display_.variable_refresh(cap);
    const double rate = floored_rate(variable && cap > 1.0 ? std::min(settings.present_rate, cap) : settings.present_rate);
    std::int64_t vblank = 0;
    std::int64_t period = 0;
    if (!variable && (settings.vsync || std::isfinite(rate)) && display_.vblank_grid(vblank, period) && period > 0) {
        return vblanks_per_slot(static_cast<double>(frequency_) / static_cast<double>(period), rate) * period;
    }
    return std::isfinite(rate) && rate > 0.0 ? static_cast<std::int64_t>(static_cast<double>(frequency_) / rate) : 0;
}

std::int64_t FrameSchedule::still_period() const {
    if (slot_period_ <= 0 || asked_period_ <= 0) {
        return slot_period_;
    }
    const std::int64_t asked = asked_slot_period();
    if (asked <= 0 || std::llabs(asked - asked_period_) * 100 <= asked_period_) {
        return slot_period_;
    }
    return std::llround(static_cast<double>(slot_period_) * static_cast<double>(asked) / static_cast<double>(asked_period_));
}

void FrameSchedule::follow_clock(std::int64_t now) noexcept {
    if (last_now_ != 0 && last_now_ - now > clock_horizon()) {
        shift_moments(now - last_now_);
        ++counts_.clock_steps;
        last_now_ = now;
        return;
    }
    last_now_ = std::max(last_now_, now);
}

void FrameSchedule::shift_moments(std::int64_t by) noexcept {
    const auto move = [by](std::int64_t& moment) {
        if (moment != 0) moment += by;
    };
    for (ScheduleSequence* s : {&sequence_, &waiting_}) {
        move(s->frame_qpc);
        move(s->step_qpc);
    }
    for (DrawnLead& drawn : drawn_leads_) move(drawn.slot);
    for (std::int64_t* moment :
         {&slot_due_, &last_slot_, &frames_anchor_, &display_from_, &display_least_rose_, &display_least_above_, &start_slot_, &start_from_,
          &locked_reference_, &locked_step_, &arrival_, &arbiter_.window, &arbiter_.settle_until, &arbiter_.trial_until,
          &arbiter_.next_try, &arbiter_.pressure_try, &arbiter_.missed_since, &arbiter_.kept_since, &arbiter_.alone_last, &gpu_warm_until_,
          &cadence_window_, &cadence_last_, &cadence_change_, &cadence_try_, &cadence_grace_until_,
          &cadence_probe_after_}) {
        move(*moment);
    }
}

void FrameSchedule::start(std::int64_t now, std::int64_t arrived, std::int64_t step, bool stopping) {
    follow_clock(now);
    const std::int64_t frequency = frequency_;
    // The list's arrival: when the game handed it over (stamped on the game's thread as it queues it), never when the
    // render thread takes it: a take waits for the picture in progress, and at Unlimited for the sequence before to
    // reach t = 1, so take times would only ever look late.
    const std::int64_t seen = arrived != 0 && arrived <= now ? arrived : now;
    // The reference. With no step moment, the arrival clock: the game's frame cadence, smoothed: the prediction one or
    // more frame periods on, pulled 1/8 toward the measured arrival, with the period tracking the game's rate (the
    // smoothed period would otherwise climb to its clamp and the takes hold the game back). A miss by a third of a
    // period or more (pause, hitch) restarts it at the measured time.
    if (frame_period_ == 0) {
        frame_period_ = frequency / kGameStepsPerSecond;
    }
    std::int64_t arrival = seen;
    const std::int64_t moment = step;
    const std::int64_t step_qpc = moment > 0 && moment <= seen ? moment : 0;
    if (moment > 0 && moment <= seen && seen - moment < frame_period_) {
        // A step clock's moment: the frame's own time, exact. Its pictures are shown a delay after it, the same for
        // every frame, so the content's time runs on the wall clock's (t linear in the present's moment across frames,
        // as the steps are). The delay covers the lists' usual lateness to the render thread (the game's update and
        // the list's making after the moment): the lateness's 97th percentile, tracked by a streaming estimate (up 0.97
        // of 0.1 ms after a later list, down 0.03 of it after an earlier one), with a 0.2 ms guard, at most one step
        // (where the next step's present request started a sequence before I-004). It moves by at most 2 % of a period a
        // frame up and 1 % down, so the content's speed changes by that and no more. A rarer late list replaces the
        // sequence before at its first slot and shows its own moment: the content keeps to the wall clock across it,
        // as a display holds a late frame and goes on, and adds no lasting delay.
        const std::int64_t late = seen - moment;
        const std::int64_t period = frequency / kGameStepsPerSecond;
        const std::int64_t quantile_step = frequency / 10000;
        late_quantile_ = std::clamp<std::int64_t>(
            late_quantile_ + (late > late_quantile_ ? quantile_step * 97 / 100 : -(quantile_step * 3 / 100)), 0, period);
        const std::int64_t wanted = std::min(late_quantile_ + frequency / 5000, period);
        if (delay_qpc_ < wanted) {
            delay_qpc_ = std::min(wanted, delay_qpc_ + period / 50);
        } else if (delay_qpc_ > wanted) {
            delay_qpc_ = std::max(wanted, delay_qpc_ - period / 100);
        }
        counts_.delay_ms_max = std::max(counts_.delay_ms_max,
                                        static_cast<double>(delay_qpc_) * 1000.0 / static_cast<double>(frequency));
        arrival = moment + delay_qpc_;
    } else if (arrival_ != 0 && seen > arrival_) {
        const std::int64_t periods = std::max<std::int64_t>(1, (seen - arrival_ + frame_period_ / 2) / frame_period_);
        const std::int64_t predicted = arrival_ + periods * frame_period_;
        const std::int64_t error = seen - predicted;
        if (periods <= 4 && std::abs(error) < frame_period_ / 3) {
            arrival = predicted + error / 8;
            frame_period_ = std::clamp<std::int64_t>(frame_period_ + error / (64 * periods),
                                                     frequency / (kGameStepsPerSecond + 2),
                                                     frequency / (kGameStepsPerSecond - 2));
        }
    }
    arrival_ = arrival;
    // With a display model the slots are the refreshes the pictures show at, a display lead after they start: the
    // reference holds that lead, so a sequence's first picture starts after its list came. It moves toward the lead by
    // the delay's bounds (2 % of a step a frame up, 1 % down), at once where none was held.
    {
        const std::int64_t period = frequency / kGameStepsPerSecond;
        if (display_delay_qpc_ == 0 || display_lead_ == 0) {
            display_delay_qpc_ = display_lead_;
        } else if (display_delay_qpc_ < display_lead_) {
            display_delay_qpc_ = std::min(display_lead_, display_delay_qpc_ + period / 50);
        } else {
            display_delay_qpc_ = std::max(display_lead_, display_delay_qpc_ - period / 100);
        }
        // Never more than a quarter step above the lead: a reference further past the slots than the next list's arrival
        // waits (next: t at or below 0) until that list replaces it, unseen, and so every list after it, no picture shown
        // while the game goes on (G10.5m item 3, suspected from the code for the 16 s freezes under gpu-ramp, where the
        // lead fell while the delay came down 1 % a frame; the [schedule] line shows the reference against the slot).
        display_delay_qpc_ = std::min(display_delay_qpc_, display_lead_ + period / 4);
    }
    waiting_ = ScheduleSequence{};
    waiting_.active = true;
    waiting_.frame_qpc = arrival + display_delay_qpc_;
    waiting_.step_qpc = step_qpc;
    // A reference locked to the vblanks keeps its place on the steps' cadence, the same vblanks after its step as the
    // one before, while its arrival stays within a quarter of a millisecond (an eighth of a vblank at most) of the
    // vblank before it or after the one after: the delay's own small moves never flip it a refresh (each flip shows a
    // picture twice or skips one, and moves every picture's moment against its step's). Set a quarter of a vblank
    // before it, so the slot clock's vblanks and the begin's take it whatever their rounding.
    if (locked_period_ > 0 && locked_step_ != 0 && step_qpc > locked_step_ &&
        step_qpc - locked_step_ <= 4 * frequency / kGameStepsPerSecond) {
        const std::int64_t vblanks = (step_qpc - locked_step_ + locked_period_ / 2) / locked_period_;
        const std::int64_t kept = locked_reference_ + vblanks * locked_period_;
        const std::int64_t give = std::min(frequency / 4000, locked_period_ / 8);
        const std::int64_t from = kept - waiting_.frame_qpc;
        if (from >= -give && from < locked_period_ + give) {
            waiting_.frame_qpc = kept - locked_period_ / 4;
        }
    }
    waiting_.stopping = stopping;
    // Nothing plays: the sequence begins at once (a slot at or before its reference waits, next). Else the playing one
    // shows the slots before the reference at their own t.
    if (!sequence_.active) {
        begin_waiting(now);
    }
}

void FrameSchedule::begin_waiting(std::int64_t now) {
    follow_clock(now);
    if (!waiting_.active) {
        return;
    }
    const std::int64_t frequency = frequency_;
    const ScheduleSettings settings = display_.settings();
    // A display whose refreshes follow the presents: the slot clock is the pacer's own, at the player's limit when that
    // is at or under the display's cap, else at the cap; its vblanks are never the clock.
    double cap = 0.0;
    const bool variable = display_.variable_refresh(cap);
    double rate = floored_rate(variable && cap > 1.0 ? std::min(settings.present_rate, cap) : settings.present_rate);
    // Pictures shown whole from a refresh on (VSync, or a swap chain that cannot tear) with the display's vblanks timed:
    // every slot is a vblank (every n-th for a rate below the refresh, kept above 60), so each picture's moment is the
    // one its vblank shows. A slot clock of its own would beat against the refreshes there: two pictures in one refresh
    // (one never seen) and a refresh shown twice, over and over. An unlimited rate with VSync off keeps no slots.
    std::int64_t vblank = 0;
    std::int64_t vblank_period = 0;
    const bool on_vblanks = !variable && (settings.vsync || std::isfinite(rate)) &&
                            display_.vblank_grid(vblank, vblank_period) && vblank_period > 0;
    std::int64_t slot_vblanks = 1;
    const auto fit_rate_to_vblanks = [&] {
        const double refresh = static_cast<double>(frequency) / static_cast<double>(vblank_period);
        slot_vblanks = vblanks_per_slot(refresh, rate);
        rate = refresh / static_cast<double>(slot_vblanks);
    };
    if (on_vblanks) {
        fit_rate_to_vblanks();
    }
    // The display model's lead, on the vblanks only (a clock of the pacer's own has no refresh to ask for).
    // Another refresh period is a mode change: its late pictures do not deepen the lead (PresentDepth::quiet).
    if (on_vblanks && lead_period_ != 0 && std::llabs(vblank_period - lead_period_) > lead_period_ / 50) {
        display_depth_.quiet(to_ns(now));
    }
    lead_period_ = on_vblanks ? vblank_period : lead_period_;
    observe_shown();
    const bool lead_was = display_lead_ != 0;
    const std::int64_t lead_before = display_lead_;
    display_lead_ = on_vblanks ? display_lead_for(now, vblank_period) : 0;
    if (lead_was && display_lead_ != 0 && vblank_period > 0) {
        // Each change moves every picture's moment by whole refreshes: told, so a run shows where they fell, and whether
        // the screen was covered (a closed wipe or a scene loading: covered=1) or in play (covered=0, brief AD: only a step
        // up to stop repeated misses).
        const long long before = std::llround(static_cast<double>(lead_before) / static_cast<double>(vblank_period));
        const long long after = std::llround(static_cast<double>(display_lead_) / static_cast<double>(vblank_period));
        if (before != after) {
            std::cerr << "[display-lead] " << before << "->" << after << " refreshes at qpc " << now
                      << " covered=" << (lead_covered() != 0 ? 1 : 0) << '\n';
        }
    }
    display_queue_ = display_lead_ != 0 ? display_.present_queue() : 0u;
    display_refresh_ = display_queue_ != 0u ? vblank_period : 0;
    ++serial_;
    ++counts_.started;
    behind_ -= behind_ != 0u ? 1u : 0u;
    sequence_ = std::exchange(waiting_, ScheduleSequence{});
    const std::int64_t arrival = sequence_.frame_qpc;
    old_path_ = display_.old_governors();
    glides_ = !on_vblanks && !old_path_ && display_.shows_when_presented();
    sequence_.generated = old_path_ ? gpu_governor(rate, sequence_.stopping, now) : arbiter(rate, sequence_.stopping, now);
    if (on_vblanks) {
        fit_rate_to_vblanks();  // a rate the governors lowered
    }
    // Dynamic resolution's budget is the slot in use, at the arbiter's pressure (I-010: one budget for k and the
    // resolution), at every rate; the old path leaves it to the present rate's.
    display_.set_resolution_budget(!old_path_ && std::isfinite(rate) && rate > 0.0
                                       ? 1000.0 / rate * arbiter_.pressure
                                       : 0.0);
    sequence_.next = 0u;
    // Present slots run on one clock at the present rate. A slot shows the game at t = (slot - reference) * 60 + lead
    // between the previous frame (0) and this one (1); the first slot with t >= 1 presents this frame itself. A slot
    // clock of k times 60 whose ticks the step's start keeps to locks to each reference with lead 1/k: k - 1 generated
    // pictures at i / k, then the frame itself on a slot, so no walk of it is thrown away (I-002). That clock is the
    // display's vblanks, all of them or every n-th, when the step is locked to them (galaxy/step_lock.h, exact with
    // in-between pictures on: the host's frame phase and display clocks start each step on the display's cadence), the
    // reference then moved to the first slot at or after it (the nearest one can lie before the list came, where the
    // delay is over half a vblank: at 480 Hz); or the pacer's own clock (a swap chain that tears, a variable
    // refresh), the step on the host's clock at exactly 60 and the slots spaced from the reference itself. Every other
    // rate with in-between pictures (144 or 165 Hz, 119.88 Hz, a variable refresh's cap off a multiple of 60) keeps a
    // free-running clock (on vblanks, the vblanks) with a fractional lead, half a slot's share of a step (the measured
    // refresh period on vblanks), and the frame itself shows at the slot nearest t = 1, at most half a slot from the
    // step's edge (PW3). With lead 0 the next reference ended every sequence just before t = 1: the frame was never
    // shown, every picture was generated, and each showed the game half a slot older. Half a slot is the most lead the
    // slots allow: the slot after the frame's then always lies at or after the next reference, so its picture starts no
    // sooner than the next list can be in (a whole slot's lead put it up to a slot before that: no list to draw, the slot
    // missed). The generated pictures stay on the line of content time against present time; only the frame's own
    // picture is off it, by half a slot at most, and the next sequence's first slot is back on it. A clock left behind
    // by a pause restarts.
    // An unlimited rate (render_config.h kUnlimitedFrameRate) has no slot clock: each picture is drawn as soon as the
    // one before is and shows the moment it is drawn for (next).
    unbounded_ = !on_vblanks && !std::isfinite(rate);
    set_slot_period(on_vblanks ? slot_vblanks * vblank_period
                    : unbounded_ ? 0
                                 : std::max<std::int64_t>(1, static_cast<std::int64_t>(static_cast<double>(frequency) / rate)));
    asked_period_ = asked_slot_period();
    // A lead needs pictures between the frames: none at 60 (every picture a real one) or with none generated.
    const std::int64_t slots = unbounded_ || sequence_.generated == 0u ? 0 : slots_per_step(rate);
    const bool locked_to_vblanks =
        on_vblanks && slots != 0 &&
        step_lock_refreshes(kGameStepNs,
                            std::llround(static_cast<double>(vblank_period) * 1e9 / static_cast<double>(frequency)),
                            true, false) == slots * slot_vblanks;  // on vblanks: the display is not taken as variable
    const bool locked = locked_to_vblanks || (!on_vblanks && slots != 0);
    const bool interpolates = !unbounded_ && sequence_.generated != 0u && slot_period_ > 0;
    sequence_.nearest = interpolates && !locked;
    sequence_.lead =
        locked ? 1.0 / static_cast<double>(slots)
        : sequence_.nearest
            ? 0.5 * std::min(1.0, static_cast<double>(slot_period_) * kGameStepRate / static_cast<double>(frequency))
            : 0.0;
    if (on_vblanks) {
        // The next slot moves to the vblank nearest where it was due, so the clock follows the display without adding
        // or dropping a slot; a clock not running starts at the vblank nearest a display lead from now.
        std::int64_t due =
            slot_due_ != 0 && std::llabs(slot_due_ - display_lead_ - now) <= slot_period_ ? slot_due_ : now + display_lead_;
        // A clock behind now (a hitch, the list later than the slot after the last frame) where a swap chain's queue
        // paces the presents: the first refresh a present made now still reaches, as next() moves a late slot. A whole
        // display lead from now left the refreshes between empty (one to three after each hitch that ended a sequence,
        // where the next list then began with nothing playing).
        std::int64_t reach = 0;
        if (slot_due_ != 0 && slot_due_ - display_lead_ < now && now - slot_due_ <= 4 * (frequency / kGameStepsPerSecond) &&
            display_queue_ != 0u && display_.queue_time(now, reach)) {
            due = std::max(slot_due_, reach);
        }
        slot_due_ = vblank + std::llround(static_cast<double>(due - vblank) / static_cast<double>(vblank_period)) *
                                 vblank_period;
        // A clock started again never takes the slot last shown, or one before it: two pictures in one refresh, the
        // second shown a refresh late and every one after it with it (a display lead a refresh lower as a list came
        // with no sequence playing put the restart from now on the slot just shown). The next is a slot after it.
        if (last_slot_ != 0 && slot_due_ <= last_slot_) {
            slot_due_ = last_slot_ + slot_period_;
        }
        // A locked reference moves to the first vblank at or after it, and where a slot is several vblanks (120 pictures
        // a second on a 240 Hz display: every second one, the step four) the slot clock moves to the reference's
        // vblanks: one picture shows a refresh longer. A step can move by a refresh against the slots' vblanks (the game's
        // clock kept on a display a little off 240 Hz, a stall such as a scene load): its reference keeps its place
        // against the step, and every picture its moment (R-009: a reference held to the slots' vblanks moved every
        // picture by a refresh at each such step).
        if (locked_to_vblanks) {
            sequence_.frame_qpc = first_tick_from(vblank, vblank_period, arrival);
            const std::int64_t refreshes =
                std::llround(static_cast<double>(sequence_.frame_qpc - slot_due_) / static_cast<double>(vblank_period));
            slot_due_ += (refreshes % slot_vblanks + slot_vblanks) % slot_vblanks * vblank_period;
        }
    }
    // The locked reference the next sequence keeps its place by (start), counted in vblanks.
    const bool keeps = locked_to_vblanks && sequence_.step_qpc != 0;
    locked_reference_ = keeps ? sequence_.frame_qpc : 0;
    locked_step_ = keeps ? sequence_.step_qpc : 0;
    locked_period_ = keeps ? vblank_period : 0;
    if (on_vblanks) {
        // The slot clock is set above, with the reference.
    } else if (unbounded_) {
        slot_due_ = now;
    } else if (!locked) {
        if (slot_due_ == 0 || now - slot_due_ > slot_period_ || slot_due_ - now > slot_period_) {
            slot_due_ = now;
        }
        // Never closer than a slot after the last picture: the slots' rate is the cap a variable refresh keeps under.
        if (last_slot_ != 0 && slot_due_ < last_slot_ + slot_period_) {
            slot_due_ = last_slot_ + slot_period_;
        }
    } else {
        // Locked rates put the slots on the reference's clock: from the reference, or the first of its slots from now
        // when it is further ahead, never at or before the slot last shown while the clock runs.
        std::int64_t due =
            arrival > now + slot_period_ ? arrival - (arrival - now) / slot_period_ * slot_period_ : arrival;
        if (slot_due_ != 0 && std::llabs(slot_due_ - now) <= slot_period_ && due <= slot_due_ - slot_period_) {
            due += ((slot_due_ - slot_period_ - due) / slot_period_ + 1) * slot_period_;
        }
        slot_due_ = due;
    }
    // Gliding, the last picture may have been drawn off the reference's slots: the next still comes no sooner than the cap.
    if (glides_ && !unbounded_ && last_slot_ != 0 && slot_due_ < last_slot_ + slot_period_ - slot_period_ / 8) {
        slot_due_ = last_slot_ + slot_period_;
    }
    // With no generated pictures there is no interval to interpolate. A reference slightly in the future must not hold
    // the only picture back while a busy queue replaces it with another sequence.
    // On a display whose refresh is n times the step's 60 (n of 2 or more) such a sequence takes the first refresh at or
    // after now and the lead on the frames' own clock, every n-th refresh from the frame before: the frames keep one
    // refresh of n when the cadence guard or the arbiter leaves no picture between (P-316), where a slot pulled to now,
    // or one already past, is shown at the next refresh of any phase (the slot clock runs at 61 and above, every
    // refresh). A clock that stopped (a list later than two frames) starts again at the first refresh from the list.
    if (sequence_.generated == 0u) {
        const std::int64_t from = now + display_lead_;
        const std::int64_t per_step =
            on_vblanks ? slots_per_step(static_cast<double>(frequency) / static_cast<double>(vblank_period)) : 0;
        if (per_step >= 2) {
            const std::int64_t frame_period = per_step * vblank_period;
            slot_due_ = frames_anchor_ != 0 && std::llabs(frames_anchor_ - from) <= 2 * frame_period
                            ? first_tick_from(frames_anchor_, frame_period, from)
                            : first_tick_from(vblank, vblank_period, from);
            frames_anchor_ = slot_due_;
        } else {
            // On vblanks the refresh at or after it: a slot off the vblanks is shown at the next, its own a refresh late.
            slot_due_ = std::min(slot_due_, on_vblanks ? first_tick_from(vblank, vblank_period, from) : from);
        }
    }
    // The pictures drawn before the lead came in were not drawn for their refreshes: the lead's rule leaves them out.
    if (display_lead_ != 0 && !lead_was) {
        display_from_ = slot_due_;
    }
}

std::int64_t FrameSchedule::to_ns(std::int64_t ticks) const noexcept {
    return ticks / frequency_ * 1'000'000'000 + ticks % frequency_ * 1'000'000'000 / frequency_;
}

std::int64_t FrameSchedule::display_lead_for(std::int64_t now, std::int64_t vblank_period) {
    std::int64_t shown = 0;
    if (vblank_period <= 0 || !display_.display_time(now, shown) || shown <= now) {
        display_least_above_ = 0;
        return 0;
    }
    // At the least the time from a present made now to the refresh that shows it, in whole refreshes (the display's own
    // hold, learnt from presents the queue did not hold: DisplayModel::displayed); above it what the pictures needed from
    // their start (present_slots.h PresentDepth); four game steps at most. Where a swap chain's
    // queue paces the presents, the least at first: a picture started then and presented as soon as it is ready reaches
    // its refresh with the queue empty before it, and each refresh above it adds to every picture's delay. At most the
    // queue's depth above the least: a picture started earlier would find the queue full, its render thread blocked past
    // the next picture's start. Elsewhere a refresh above the least at first (the picture's own work, with no queue to
    // pace it). Each step of the lead moves every picture's moment by a refresh, so it steps only where the pictures'
    // needs ask (R-009: a step up every few seconds was the refresh period read a tick shorter, PresentDepth::depth). The
    // queue's lead above the least is the pictures' own; the least is the display's hold, followed down as well as up
    // (a compositor that holds pictures a refresh more for a while, as around a scene load, leaves no lead above it).
    const std::int64_t unit = to_ns(vblank_period);
    const std::int64_t least = to_ns(shown - now);
    const auto queue = static_cast<std::int64_t>(display_.present_queue());
    // The lead stays still in play (brief AD): it moves to what the pictures' needs ask for only while a wipe covers the
    // screen or a scene loads (the boot's title to galaxy load among them, which no wipe covers), or where the game does
    // not tell (lead_covered); in play one step up to stop repeated misses, one reported event (PresentDepth). A least that
    // fell in play is held, with the lead above it, until the screen is next covered. R-009: a step up at the boot's loads
    // held the lead a refresh up for 100 s of play (match delay 19.0 -> 23.2 ms), then it came down in play; the boot's
    // load is a load since G10.5.
    // The least, too, moves only then: in play it is held where it was, up as well as down, and where it may move it rises
    // a refresh a second at most. R-009: at the boot's load (in play by the game's signal then) one second of Vulkan's
    // present reports, every one held by the load's stall, read as a display holding pictures 15 refreshes; the least took
    // the lead to 15 and 16 refreshes at once and the hold kept it there 25 s, to the first wipe (67 ms of delay, and the
    // schedule's in-between pictures stopped with it). On every renderer the lead is never above the queue's depth and two
    // refreshes (brief AD); with no queue (presents that ask their refresh, Android's compositor holding up to 2) the
    // display's most hold stands for it.
    // One rise in play there is, where a queue paces the presents: the system began to hold every picture a refresh longer
    // (a window it composes again, a card a refresh late with each picture). Held at the old least, no present reaches the
    // slot after the one before it any more: every second slot is lost and the rate stays at half until the screen is next
    // covered (165 Hz: 78 to 80 a second; a 240 Hz laptop's compositor did it for seconds at a time). The reports' own hold
    // is the least of a whole second; standing above the held one for another, it is no stall's, and the least follows it
    // up a refresh. It comes down as before, with the screen covered.
    const bool may_move = lead_covered() != 0;
    const std::int64_t top = (queue != 0 ? queue : DisplayModel::kStallHeld) + 2;
    std::int64_t least_units = std::min((least + unit - 1) / unit, top);
    if (display_least_units_ != 0) {
        if (!may_move) {
            const bool above = queue != 0 && least_units > display_least_units_;
            display_least_above_ = !above ? 0 : display_least_above_ != 0 ? display_least_above_ : now;
            const bool follows = above && now - display_least_above_ >= kLeastFollowsSeconds * frequency_;
            least_units = display_least_units_ + (follows ? 1 : 0);
            if (follows) {
                display_least_above_ = 0;
                display_depth_.least_rose();
            }
        } else if (least_units > display_least_units_) {
            const bool due = now - display_least_rose_ >= frequency_;
            least_units = display_least_units_ + (due ? 1 : 0);
            display_least_rose_ = due ? now : display_least_rose_;
        } else if (queue != 0 && least_units < display_least_units_) {
            display_depth_.lower((display_least_units_ - least_units) * unit);
        }
    }
    display_least_units_ = least_units;
    display_least_above_ = may_move ? 0 : display_least_above_;
    const std::int64_t least_ns = least_units * unit;
    const std::int64_t most = std::min(queue != 0 ? least_ns + queue * unit : 4 * kGameStepNs, top * unit);
    const std::int64_t depth = display_depth_.depth(queue != 0 ? least_ns : least_ns + unit, least_ns, most, unit);
    return std::min((depth + unit / 2) / unit, top) * vblank_period;
}

void FrameSchedule::observe_shown() {
    // The depth moves only while the screen is covered or a scene loads (or where the game does not tell), to what the
    // pictures' needs ask for; a load's windows are kept as a load's (display_lead_for). A refresh-rate change or a stage
    // load leaves the late pictures of the next 2 s out.
    const int covered = lead_covered();
    display_depth_.allow(covered != 0, covered == 1);
    display_depth_.gpu(static_cast<std::int64_t>(display_.generated_gpu_ms() * 1e6));
    const std::int64_t quiet = g_pacing_quiet_qpc.load(std::memory_order_relaxed);
    if (quiet != quiet_seen_) {
        quiet_seen_ = quiet;
        display_depth_.quiet(to_ns(quiet));
    }
    ShownPicture picture;
    if (display_.last_shown(picture) && display_lead_ != 0 && picture.period > 0 && picture.slot >= display_from_) {
        // The lead it was drawn with less its margin (ready that long before the last present that still reaches its
        // slot): the lead it needed from its start, the display's hold included, whatever lead it had.
        std::int64_t lead = display_lead_;
        for (const DrawnLead& drawn : drawn_leads_) {
            if (drawn.slot == picture.slot) lead = drawn.lead;
        }
        const std::int64_t period = to_ns(picture.period);
        display_depth_.observe(to_ns(picture.slot), to_ns(picture.earliest), to_ns(picture.shown),
                               to_ns(lead - picture.margin), period, period / 2);
    }
}

// As many generated frames per game frame as the GPU fits in nine tenths of a game step. A generated frame walks the
// whole frame list, so a game frame costs about (k + 1) generated frame times. k drops at once when over budget and
// rises after 2 s with current native scene timings (10 s for temporal reconstruction). Only temporal reconstruction
// needs a generated-frame retry; native scene frames keep its cost estimate live. A capped sequence runs the slot clock
// at 60 * (k + 1).
unsigned FrameSchedule::gpu_governor(double& rate, bool stopping, std::int64_t now) {
    constexpr double budget_ms = 0.9 * 1000.0 / kGameStepRate;
    const unsigned configured = stopping ? 0u : frames_;
    if (configured == 0u) {
        return configured;
    }
    const unsigned allowed = std::min(configured, cadence_cap_);
    // A benchmark shows as many generated frames as the GPU makes (render_config.h apply_benchmark_presenting): no
    // budget.
    if (display_.benchmark()) {
        if (allowed >= configured) {
            return configured;
        }
        ++counts_.gpu_capped;
        rate = kGameStepRate * static_cast<double>(allowed + 1u);
        return allowed;
    }
    if (serial_ - gpu_checked_ >= 30u && now >= gpu_warm_until_) {
        gpu_checked_ = serial_;
        const double generated_ms = display_.generated_gpu_ms();
        if (generated_ms > 0.0) {
            // With the temporal upscaler on generated frames the frame at t = 1 is one too; when no generated frame fits
            // beside it, the game frames take the upscaler instead (the same frames for less GPU time).
            const bool upscaled = display_.temporal_upscaling();
            const double fit = std::floor(budget_ms / generated_ms) - (upscaled ? 2.0 : 1.0);
            if (upscaled && fit < 1.0) {
                display_.suspend_temporal_upscaling(generated_ms);
            }
            const unsigned fits = fit < 1.0 ? 0u : static_cast<unsigned>(std::min(fit, static_cast<double>(configured)));
            if (fits < gpu_cap_) {
                gpu_cap_ = fits;
                gpu_cap_serial_ = serial_;
            } else if (fits > gpu_cap_ && serial_ - gpu_cap_serial_ >= (display_.temporal_upscaling() ? 600u : 120u)) {
                gpu_cap_ = std::min(fits, step_up(gpu_cap_));
                gpu_cap_serial_ = serial_;
            }
        }
        // Temporal reconstruction needs its own generated-frame measurement. Native replay has a fresh measurement
        // from every completed scene frame, so never inject a known over-budget probe into play.
        if (display_.temporal_upscaling() && gpu_cap_ == 0u && serial_ - gpu_cap_serial_ >= 1200u) {
            gpu_cap_ = 1u;  // measure one generated frame again
            gpu_cap_serial_ = serial_;
            display_.reset_generated_gpu_ms();
        }
    }
    const unsigned generated = std::min(allowed, gpu_cap_);
    if (generated >= configured) {
        return configured;
    }
    ++counts_.gpu_capped;
    rate = kGameStepRate * static_cast<double>(generated + 1u);
    return generated;
}

// The arbiter (FRAME-MODEL 2.16 target 5; I-010, P-315, P-318, P-019). One owner of k and of dynamic resolution's
// budget, against one budget: the slot in use. The display's rate is filled first (k up to what it takes), and
// resolution has the rest of the slot (begin_waiting gives dynamic resolution the slot times the pressure). Over
// budget, resolution falls first: k falls only when the generated pictures' GPU time, scaled to the resolution floor,
// does not fit the step, two windows in a row and never on a time read within the settle after a change (whose own
// load moved the clock: P-315), and then to the most that fit at the floor. k comes back by trial, kept when its window
// keeps its slots and its own GPU reading fits. Pictures late or the
// render thread's time a picture over the slot (P-318), and a device near its heat limit (P-019), lower the pressure:
// they act by resolution, never by k. G10.6 adds two inputs that act before a miss, by resolution too: pictures whose
// ready times use more than three quarters of their room (kTightPictures), and a heat forecast ten seconds on that
// rises from the light threshold (kWarmFrom); --diagnostics arbiter-late keeps the arbiter to lates and 0.9 alone.
// Late windows with the resolution at its floor for ten seconds are the missed target the settings say
// (target_missed), with its cause in the trace; nothing switches by itself, no rate is voted. Judged every half second.
unsigned FrameSchedule::arbiter(double& rate, bool stopping, std::int64_t now) {
    const unsigned configured = stopping ? 0u : frames_;
    const unsigned display_most = configured != 0u ? arbiter_most(configured) : 0u;
    const unsigned most = std::min(display_most, cadence_cap_);
    // Judged at every rate: with no in-between pictures (k of 0, the rate of 60 and under) the pressure, dynamic
    // resolution's budget and the game mode's ceiling still answer (G10.5m), only k has nothing to move.
    if (!display_.benchmark() && now - arbiter_.window >= frequency_ / 2) {
        judge_window(most, now);
    }
    if (configured == 0u) {
        return 0u;
    }
    // A benchmark shows as many generated pictures as the GPU makes (render_config.h apply_benchmark_presenting).
    // Gliding, the count bounds nothing that the card's time does not: a lower rung would only lower the slots' rate.
    const unsigned fit = glides_ && arbiter_.cap != 0u ? kNoLimit : arbiter_.cap;
    const unsigned generated = display_.benchmark() ? most : std::min(most, fit);
    if (generated >= configured) {
        return configured;
    }
    // Under variable refresh at the cap the display's own bound limits k, not the rate: the slots stay at the cap (the
    // pacer's clock, G2.2 and G2.3), the display's rate filled.
    if (generated == display_most) {
        return generated;
    }
    ++counts_.gpu_capped;
    rate = kGameStepRate * static_cast<double>(generated + 1u);
    return generated;
}

unsigned FrameSchedule::arbiter_most(unsigned configured) const {
    double cap = 0.0;
    if (display_.variable_refresh(cap) && cap > 1.0) {
        // At least one under a cap between 60 and 120, whose pictures between the frames are one or none a step.
        const double fits = std::floor(cap / kGameStepRate + 1e-3) - 1.0;
        return std::min(configured, fits < 1.0 ? 1u : static_cast<unsigned>(fits));
    }
    return configured;
}

std::int64_t FrameSchedule::judged_slot() const noexcept {
    if (frames_ == 0u && arbiter_.alone_period > 0) {
        return arbiter_.alone_period;
    }
    return slot_period_ > 0 ? slot_period_ : frequency_ / kGameStepsPerSecond;
}

void FrameSchedule::judge_window(unsigned most, std::int64_t now) {
    Arbiter& a = arbiter_;
    const std::int64_t frequency = frequency_;
    const bool trace = display_.tracing();
    // Pictures alone: the slots their time between them missed. More than one, or a hitch (a pipeline made, a scene's first picture) would be
    // the load that a lower resolution answers.
    double late_pictures = static_cast<double>(a.late);
    if (a.alone_over > a.alone_period) {
        late_pictures += static_cast<double>(a.alone_over) / static_cast<double>(a.alone_period);
    }
    const double late_share = late_pictures > 0.0 ? late_pictures / (static_cast<double>(a.slots) + late_pictures) : 0.0;
    const double slot_ms = static_cast<double>(judged_slot()) * 1000.0 / static_cast<double>(frequency);
    const double wall_ms =
        a.drawn != 0u ? static_cast<double>(a.spent) * 1000.0 / static_cast<double>(frequency) / static_cast<double>(a.drawn)
                      : 0.0;
    const bool late = late_share > kLateShare || wall_ms > slot_ms;
    const bool calm = late_share <= kCalmShare && wall_ms < 0.8 * slot_ms;
    // G10.6's inputs before a miss (off with --diagnostics arbiter-late, the fall-back): the ready times against their
    // room, the render thread's against the slot and, where a depth holds the pictures, the depth's own figure.
    const bool early_inputs = !display_.late_arbiter();
    const double drawn_tight = a.drawn != 0u ? static_cast<double>(a.tight) / static_cast<double>(a.drawn) : 0.0;
    double depth_tight = 0.0;
    if (!display_.ready_tight(depth_tight)) {
        depth_tight = display_lead_ != 0 ? display_depth_.ready_tight() : 0.0;
    }
    const double tight_share = std::max(drawn_tight, depth_tight);
    const bool tight = early_inputs && tight_share > kTightPictures;
    a.window = now;
    a.slots = a.late = a.drawn = a.spent = a.tight = 0u;
    a.alone_over = 0;
    // The arbiter's own limit (above `most` it limits nothing: the cadence guard's or the display's is lower).
    const unsigned running = std::min(a.cap, most);
    unsigned sixteenths = 16u;
    unsigned floor = 16u;
    const bool scaled = display_.resolution(sixteenths, floor);
    const double headroom = display_.thermal_headroom();
    // The heat ten seconds on: rising from the light threshold (or kWarmFrom where the device names none) acts before 0.9.
    const double ahead = early_inputs ? display_.thermal_ahead() : 0.0;
    const double light = display_.thermal_light() > 0.0 ? display_.thermal_light() : kWarmFrom;
    const bool warming = ahead > 0.0 && headroom >= light && ahead >= headroom + kWarmingRise;
    const auto say = [&](const char* what) {
        if (trace) {
            std::cerr << "[arbiter] " << what << " k=" << a.cap << " pressure=" << a.pressure << " late=" << late_share
                      << " wall-ms=" << wall_ms << " slot-ms=" << slot_ms << " tight=" << tight_share
                      << " sixteenths=" << sixteenths << '/' << floor << " headroom=" << headroom << " ahead=" << ahead
                      << '\n';
        }
    };
    // The game mode's ceiling (G10.9), given at each change and logged whether traced or not: a player's mode change.
    const int mode = display_.game_mode();
    const unsigned ceiling = resolution_ceiling(mode, display_.battery_ignored());
    if (ceiling != ceiling_) {
        ceiling_ = ceiling;
        display_.set_resolution_ceiling(ceiling);
        std::cerr << "[arbiter] game mode " << mode << ": the resolution's ceiling " << ceiling << "/16\n";
    }
    // The generated pictures' GPU time scaled to the resolution floor, against the step (resolution first: k answers
    // only for what the floor cannot take). With the temporal upscaler on generated pictures the frame at t = 1 is one
    // too.
    const double gpu_ms = display_.generated_gpu_ms();
    const double shrink = scaled && sixteenths > 0u
                              ? static_cast<double>(floor) * static_cast<double>(floor) /
                                    (static_cast<double>(sixteenths) * static_cast<double>(sixteenths))
                              : 1.0;
    const double at_floor = gpu_ms * std::min(shrink, 1.0);
    const double extra = display_.temporal_upscaling() ? 2.0 : 1.0;
    // Gliding, the pictures a step are as many as the card makes: only whether one fits is asked.
    const auto fits = [&](unsigned k) {
        const unsigned asked = glides_ ? std::min(k, 1u) : k;
        return !(gpu_ms > 0.0) || (static_cast<double>(asked) + extra) * at_floor <= 0.9 * 1000.0 / kGameStepRate;
    };
    // A trial of a higher k ends: kept when its window kept its slots and its GPU time, read under the load it made,
    // fits; else undone and the next try twice as far off.
    if (a.trial_until != 0 && now >= a.trial_until) {
        if (((late && !glides_) || !fits(running)) && a.trial_from != kUnboundedGeneratedFrames) {
            a.cap = a.trial_from;
            a.backoff_s = std::min<std::int64_t>(a.backoff_s * 2, 64);
            a.settle_until = now + 2 * frequency;
            say("trial undone");
        } else {
            a.backoff_s = std::max<std::int64_t>(a.backoff_s / 2, 2);
            say("trial kept");
        }
        a.trial_until = 0;
        a.trial_from = kUnboundedGeneratedFrames;
        a.next_try = now + a.backoff_s * frequency;
        return;
    }
    // Resolution first: k falls only where the GPU time at the floor does not fit the step.
    if (now >= a.settle_until && gpu_ms > 0.0 && running > 0u && a.trial_until == 0) {
        if (!fits(running)) {
            if (++a.over >= 2u) {
                // The most that fit at the floor (running may be unbounded: an unlimited rate).
                const double room = std::floor(0.9 * 1000.0 / kGameStepRate / at_floor + 1e-9) - extra;
                const unsigned k = room < 1.0 ? 0u : static_cast<unsigned>(std::min(room, static_cast<double>(running)));
                if (k == 0u && display_.temporal_upscaling()) {
                    display_.suspend_temporal_upscaling(gpu_ms);
                }
                a.cap = k;
                a.over = 0u;
                a.settle_until = now + 2 * frequency;
                a.next_try = now + a.backoff_s * frequency;
                say("k falls");
                return;
            }
        } else {
            a.over = 0u;
        }
    }
    // The display's rate filled first: a higher k tried, judged by its slots, not by a GPU time its own lower load left.
    if (a.cap < most && a.trial_until == 0 && now >= a.next_try && now >= a.settle_until && !late) {
        a.trial_from = a.cap;
        a.cap = std::min(most, step_up(a.cap));
        a.trial_until = now + 2 * frequency;
        a.settle_until = now + frequency;
        say("trial");
        return;
    }
    // The pressure: late pictures, a render thread over the slot or a device near its heat limit lower the resolution's
    // share of the slot; a calm, cool window lets a lower one be tried higher, with back-off.
    const bool hot = headroom >= 0.9;
    if (late || hot || tight || warming) {
        if (a.pressure_trial) {
            a.pressure_backoff_s = std::min<std::int64_t>(a.pressure_backoff_s * 2, 64);
            a.pressure_trial = false;
        }
        const double before = a.pressure;
        a.pressure = std::max(kLeastPressure, a.pressure * (late ? 0.85 : 0.9));
        a.pressure_try = now + a.pressure_backoff_s * frequency;
        const Acted input = late ? Acted::Late : hot ? Acted::Hot : tight ? Acted::Tight : Acted::Warming;
        if (a.pressure != before) {
            if (a.first == Acted::None) a.first = input;
            say(input == Acted::Late    ? "late: resolution falls"
                : input == Acted::Hot   ? "hot: resolution falls"
                : input == Acted::Tight ? "ready times near the slot: resolution falls"
                                        : "warming (the forecast): resolution falls");
        }
    } else if (calm && headroom < 0.75 && (!early_inputs || tight_share <= kTightPictures / 2.0)) {
        if (a.pressure_trial) {
            a.pressure_backoff_s = std::max<std::int64_t>(a.pressure_backoff_s / 2, 2);
            a.pressure_trial = false;
        }
        if (a.pressure < 1.0 && now >= a.pressure_try) {
            a.pressure = std::min(1.0, a.pressure * 1.1);
            a.pressure_trial = true;
            a.pressure_try = now + a.pressure_backoff_s * frequency;
            say("calm: resolution tried higher");
        }
    }
    // The missed target: late windows with the resolution at its floor (or none to lower) for ten seconds; it clears
    // after ten seconds of windows that are not late.
    const bool floor_reached = !scaled || sixteenths <= floor;
    if (late && floor_reached) {
        a.kept_since = 0;
        if (a.missed_since == 0) a.missed_since = now;
        if (!a.missed && now - a.missed_since >= 10 * frequency) {
            a.missed = true;
            say("target missed");
        }
    } else {
        a.missed_since = 0;
        if (!late) {
            if (a.kept_since == 0) a.kept_since = now;
            if (a.missed && now - a.kept_since >= 10 * frequency) {
                a.missed = false;
                say("target held");
            }
        }
    }
}

// Generated frames must never cost the game its own frames. Each game frame shown is timed against the frame period: an
// interval above 1.5 periods missed VIs. A miss is the generated frames' when the interval would not have missed without
// their render-thread time: the game waited on the render thread, and would have waited that much less (at most what
// it waited). The rest are the game's own, as a scene's first frames, whose decoding, uploads and pipelines keep the
// render thread far longer than generated frames do. Two or more of the generated frames' misses a second, and no
// fewer than the game's own, take generated frames away to the next lower present rate (to half of them at eight). The
// game's own misses three seconds in a row above their lowest rate are probed, for threads that share a CPU's cores:
// the next lower rate for a second, kept only if the misses halve. A try of the next higher rate is undone at its first
// miss of the generated frames'. Tries and probes follow a clean interval that doubles after each failed one (2 s to
// 64 s: a scene's first frames back the render thread up for a second or two) and halves after a try that held.
void FrameSchedule::restart_governors(std::int64_t now) {
    arbiter_ = Arbiter{};
    arbiter_.window = now;
    arbiter_.settle_until = now + frequency_;  // one second of generated-picture times left out
    if (frames_ == 0u) {
        display_.set_resolution_budget(0.0);
    }
    gpu_cap_ = kUnboundedGeneratedFrames;
    gpu_cap_serial_ = serial_;
    gpu_checked_ = serial_;
    gpu_warm_until_ = now + frequency_;  // one second of generated-frame times left out
    display_.reset_generated_gpu_ms();
    cadence_cap_ = kUnboundedGeneratedFrames;
    cadence_interval_s_ = 2u;
    cadence_try_ = 0;
    cadence_change_ = now;
    cadence_last_ = 0;
    cadence_grace_until_ = now + frequency_ * 3 / 2;
    cadence_own_windows_ = 0u;
    cadence_probe_ = false;
    cadence_probe_after_ = now;
}

void FrameSchedule::note_cadence(std::int64_t now, std::uint64_t waited_total) {
    const std::int64_t frequency = frequency_;
    const bool trace = display_.tracing();
    // The game frame period the arrivals follow (start's smoothed estimate), else the game step.
    const std::int64_t period = frame_period_ != 0 ? frame_period_ : frequency / kGameStepsPerSecond;
    // Since the frame before: the game's waits on the render thread, and the render thread's generated frame time.
    const auto waited = static_cast<std::int64_t>(waited_total - cadence_wait_seen_);
    const auto generated_time = static_cast<std::int64_t>(generated_spent_ - cadence_generated_seen_);
    cadence_wait_seen_ = waited_total;
    cadence_generated_seen_ = generated_spent_;
    const auto restart_window = [&] {
        cadence_window_ = now;
        cadence_frames_ = 0u;
        cadence_misses_ = 0u;
        cadence_own_ = 0u;
        cadence_wait_ = 0u;
        cadence_presented_seen_ = presented_total_;
    };
    if (cadence_last_ == 0 || now - cadence_last_ > 4 * frequency) {
        // First frame, or a pause (menu, load): a new window.
        cadence_last_ = now;
        restart_window();
        return;
    }
    const std::int64_t interval = now - cadence_last_;
    cadence_last_ = now;
    if (now < cadence_grace_until_) {
        // Just after a rate or upscaler change: its one-time work is no measure.
        restart_window();
        return;
    }
    ++cadence_frames_;
    cadence_wait_ += static_cast<std::uint64_t>(waited);
    const auto missed_in = [period](std::int64_t span) {
        return span > period * 3 / 2 ? static_cast<std::uint32_t>((span + period / 2) / period) - 1u : 0u;
    };
    const std::uint32_t missed = missed_in(interval);
    const std::uint32_t own = missed_in(interval - std::min(waited, generated_time));
    cadence_misses_ += missed - own;
    cadence_own_ += own;
    unsigned running = std::min({frames_, cadence_cap_, gpu_cap_});
    if (running == kUnboundedGeneratedFrames) {
        // No bound (an unlimited rate): the generated frames a game frame showed in this window are the count running.
        const std::uint64_t shown =
            (presented_total_ - cadence_presented_seen_) / std::max<std::uint64_t>(cadence_frames_, 1u);
        running = static_cast<unsigned>(std::min<std::uint64_t>(shown, kUnboundedGeneratedFrames - 1u));
    }
    const bool trying = cadence_try_ != 0 && now - cadence_try_ < 4 * frequency;
    const auto drop = [&](unsigned cap, const char* why) {
        if (trace) {
            std::cerr << "[interp-cadence] " << why << ' ' << running << "->" << cap << '\n';
        }
        if (trying) {
            cadence_interval_s_ = std::min(cadence_interval_s_ * 2u, 64u);
        }
        // The walk at t = 1 alone costs the game its frames when it takes a quarter of a frame or more.
        const double generated_ms = display_.generated_gpu_ms();
        if (cap == 0u && display_.temporal_upscaling() && generated_ms * 4.0 >= 1000.0 / kGameStepRate) {
            display_.suspend_temporal_upscaling(generated_ms);
        }
        cadence_cap_ = cap;
        cadence_change_ = now;
        cadence_try_ = 0;
        ++counts_.cadence_drops;
    };
    if (trying && missed != own && running > 0u) {
        drop(step_down(running), "try undone");
        return;
    }
    const std::int64_t elapsed = now - cadence_window_;
    if (elapsed < frequency) {
        return;
    }
    const double seconds = static_cast<double>(elapsed) / static_cast<double>(frequency);
    cadence_fps_ = static_cast<double>(cadence_frames_) / seconds;
    const double theirs = static_cast<double>(cadence_misses_) / seconds;
    const double own_rate = static_cast<double>(cadence_own_) / seconds;
    if (trace && cadence_misses_ + cadence_own_ != 0u) {
        std::cerr << "[interp-cadence] window generated-misses=" << cadence_misses_ << " own-misses=" << cadence_own_
                  << " running=" << running
                  << " game-wait-ms=" << static_cast<double>(cadence_wait_) * 1000.0 / static_cast<double>(frequency)
                  << " seconds=" << seconds << '\n';
    }
    restart_window();
    if (cadence_probe_) {
        // The probe's second: misses that halved with fewer generated frames were theirs, and the lower rate stays;
        // otherwise they are the game's own at that level, and the generated frames come back.
        cadence_probe_ = false;
        cadence_own_windows_ = 0u;
        if (own_rate <= cadence_probe_misses_ * 0.5) {
            cadence_change_ = now;
            ++counts_.cadence_drops;
        } else {
            if (trace) {
                std::cerr << "[interp-cadence] probe undone " << cadence_cap_ << "->" << cadence_probe_restore_ << '\n';
            }
            cadence_cap_ = cadence_probe_restore_;
            cadence_own_misses_ = cadence_probe_misses_;
            cadence_interval_s_ = std::min(cadence_interval_s_ * 2u, 64u);
        }
        cadence_probe_after_ = now + static_cast<std::int64_t>(cadence_interval_s_) * frequency;
        return;
    }
    const bool own_excess = running > 0u && own_rate - cadence_own_misses_ >= 2.0;
    cadence_own_misses_ = std::min(cadence_own_misses_, own_rate);
    cadence_own_windows_ = own_excess ? cadence_own_windows_ + 1u : 0u;
    if (running > 0u && theirs >= 2.0 && theirs >= own_rate) {
        drop(theirs >= 8.0 ? std::min(step_down(running), running / 2u) : step_down(running), "drop");
        return;
    }
    if (cadence_own_windows_ >= 3u && now >= cadence_probe_after_) {
        if (trace) {
            std::cerr << "[interp-cadence] probe " << running << "->" << step_down(running) << '\n';
        }
        cadence_probe_ = true;
        cadence_probe_restore_ = cadence_cap_;
        cadence_probe_misses_ = own_rate;
        cadence_cap_ = step_down(running);
        cadence_try_ = 0;
        return;
    }
    if (cadence_try_ != 0 && now - cadence_try_ >= 4 * frequency) {
        // The try held.
        cadence_interval_s_ = std::max(cadence_interval_s_ / 2u, 2u);
        cadence_try_ = 0;
    }
    if (cadence_cap_ >= frames_) {
        return;
    }
    if (now - cadence_change_ >= static_cast<std::int64_t>(cadence_interval_s_) * frequency) {
        const unsigned up = step_up(cadence_cap_);
        if (trace) {
            std::cerr << "[interp-cadence] try " << cadence_cap_ << "->" << up << '\n';
        }
        cadence_cap_ = up;
        cadence_change_ = now;
        cadence_try_ = now;
    }
}

// The present rate with `generated` generated frames per game frame (start): with all of them the target, else 60 a
// second for the frame and each generated frame; on timed vblanks (start's on_vblanks), a whole number of vblanks a
// slot.
double FrameSchedule::rate_with(unsigned generated) const {
    if (generated == 0u) {
        return kGameStepRate;
    }
    const ScheduleSettings settings = display_.settings();
    double rate = generated < frames_ ? kGameStepRate * static_cast<double>(generated + 1u)
                                      : floored_rate(settings.present_rate);
    std::int64_t vblank = 0;
    std::int64_t vblank_period = 0;
    if ((settings.vsync || std::isfinite(rate)) && display_.vblank_grid(vblank, vblank_period) && vblank_period > 0) {
        const double refresh = static_cast<double>(frequency_) / static_cast<double>(vblank_period);
        rate = refresh / static_cast<double>(vblanks_per_slot(refresh, rate));
    }
    return rate;
}

// On a 240 Hz display two generated frames show 120 Hz, as one does: the step goes to the fewer.
unsigned FrameSchedule::step_down(unsigned generated) const {
    const unsigned from = std::min(generated, frames_);
    const double rate = rate_with(from);
    for (unsigned k = from; k > 0u; --k) {
        if (rate_with(k - 1u) < rate - 0.5) {
            return k - 1u;
        }
    }
    return 0u;
}

// With no bound (an unlimited rate) all of them: as many as the device makes (the GPU budget still bounds play,
// gpu_governor).
unsigned FrameSchedule::step_up(unsigned generated) const {
    if (frames_ == kUnboundedGeneratedFrames) {
        return frames_;
    }
    const double rate = rate_with(std::min(generated, frames_));
    for (unsigned k = generated + 1u; k < frames_; ++k) {
        if (rate_with(k) > rate + 0.5) {
            return k;
        }
    }
    return frames_;
}

SchedulePicture FrameSchedule::show_unseen(std::int64_t now) {
    SchedulePicture picture;
    follow_clock(now);
    if (!waiting_.active || !frame_owed()) {
        return picture;
    }
    behind_ = kBehindSequences;
    std::int64_t slot = now;
    if (!unbounded_) {
        std::int64_t vblank = 0;
        std::int64_t period = 0;
        const bool on_vblanks = lead_period_ != 0 && display_.vblank_grid(vblank, period) && period > 0;
        std::int64_t reach = 0;
        slot = display_queue_ != 0u && display_.queue_time(now, reach) ? reach : now + display_lead_;
        if (on_vblanks) {
            slot = first_tick_from(vblank, period, slot);
        }
        // Its own slot where that is sooner, and never the slot of the picture before it.
        slot = std::min(slot, std::max(slot_due_, now));
        if (last_slot_ != 0 && slot <= last_slot_) {
            slot = last_slot_ + (on_vblanks ? period : slot_step());
        }
        // The frames' own clock goes on from here: at its old phase each frame after this one would wait again.
        if (sequence_.generated == 0u && frames_anchor_ != 0) {
            frames_anchor_ = slot;
        }
        slot_due_ = slot + slot_step();
        last_slot_ = slot;
        ++arbiter_.slots;
    } else {
        slot_due_ = now;
        ++arbiter_.slots;
    }
    drawn_leads_[drawn_next_] = {slot, display_lead_};
    drawn_next_ = (drawn_next_ + 1u) % drawn_leads_.size();
    picture.kind = SchedulePicture::Kind::Frame;
    picture.slot = slot;
    picture.t = 1.0;
    sequence_.active = false;
    return picture;
}

bool FrameSchedule::supersede() noexcept {
    if (!sequence_.active) {
        return false;
    }
    if (sequence_.next == 0u) {
        behind_ = kBehindSequences;
    }
    sequence_.active = false;
    ++counts_.superseded;
    return true;
}

void FrameSchedule::forget() noexcept {
    sequence_ = {};
    waiting_ = {};
    shown_list_ = nullptr;
    locked_reference_ = locked_step_ = locked_period_ = 0;
    last_slot_ = 0;
    behind_ = 0u;
}

double FrameSchedule::t_at(std::int64_t slot, std::int64_t reference, double lead) const noexcept {
    return static_cast<double>(slot - reference) * kGameStepRate / static_cast<double>(frequency_) + lead;
}

double FrameSchedule::slot_t() const noexcept {
    return t_at(slot_due_, sequence_.frame_qpc, sequence_.lead);
}

SchedulePicture FrameSchedule::next(std::int64_t now, bool flush) {
    SchedulePicture picture;
    follow_clock(now);
    observe_shown();
    // Slots run on the clock with VSync too: a present that waits for the display would hold back the frame chunks
    // behind it. A slot's picture starts the display lead before it.
    if (!busy() || (!flush && now < slot_due())) {
        return picture;
    }
    // A swap chain's queue paces the presents (no time is asked) and nothing holds a picture once it is presented: it is
    // shown at the refresh after the one the picture before it is due at, or at the first a present made now reaches,
    // whichever is later (queue_time), and is drawn for that refresh. Before the slot (the lead above what the queue
    // holds: no picture before it waiting) the start waits until a present reaches the slot, on the render thread's own
    // wait for its start (slot_due), so the picture is never shown early. After it (a stall, a late picture) the slot
    // clock moves to that refresh.
    std::int64_t reach = 0;
    const bool queued = !flush && display_queue_ != 0u && !unbounded_ && display_.queue_time(now, reach);
    if (queued) {
        // In whole refreshes, the nearest: the model's refreshes and the slot clock's vblanks are the same display's.
        const std::int64_t offset = reach - slot_due_ + display_refresh_ / 2;
        const std::int64_t later = (offset >= 0 ? offset : offset - display_refresh_ + 1) / display_refresh_;
        if (later < 0) {
            start_slot_ = slot_due_;
            start_from_ = now - later * display_refresh_;
            return picture;
        }
        if (later > 0) {
            slot_due_ += later * display_refresh_;
            const std::int64_t missed = (later * display_refresh_ + slot_step() - 1) / slot_step();
            counts_.late_slots += static_cast<std::uint64_t>(missed);
            arbiter_.late += static_cast<std::uint64_t>(missed);
            // Where a picture's work fits its slot, a start a refresh sooner reaches it: the depth's to answer (PresentDepth).
            const double drawn = arbiter_.drawn != 0u ? static_cast<double>(arbiter_.spent) / static_cast<double>(arbiter_.drawn) : 0.0;
            if (std::max(drawn, display_.generated_gpu_ms() * 1e-3 * static_cast<double>(frequency_)) < static_cast<double>(slot_step())) {
                display_depth_.unreached();
            }
        }
    }
    // Gliding, a picture that starts after its slot is drawn for now: it is shown when it is ready, so its t is that
    // moment's, and the next slot is a period on. A wake a tenth of a millisecond late keeps the slot.
    if (glides_ && !flush && !unbounded_ && slot_period_ > 0 && now - slot_due_ > frequency_ / 10000) {
        const std::int64_t missed = (now - slot_due_) / slot_period_;
        counts_.late_slots += static_cast<std::uint64_t>(missed);
        arbiter_.late += static_cast<std::uint64_t>(missed);
        slot_due_ = now;
    }
    // With no slot clock (an unlimited rate) the picture shows the moment it is drawn for.
    const std::int64_t slot = unbounded_ ? now : slot_due_;
    if (waiting_.active) {
        // The waiting sequence begins at the first slot past its reference, or at once when nothing plays; until then
        // the playing sequence shows the slots at its own t (N-1084). Its t is read with the playing one's lead, which
        // it takes as it begins unless the rate changed. A slot where it is at 0 shows the playing one's frame. On a
        // locked clock its first slot is the first at or after its reference (begin_waiting), so the slot before, where
        // the playing one shows its own frame, never begins it. On a clock not locked the slot nearest the playing one's
        // t = 1 shows its frame even where the waiting one's t is past 0 there (by half a slot at most, before its
        // reference): the slot after, at or after that reference, begins the waiting one.
        std::int64_t reference = waiting_.frame_qpc;
        if (sequence_.lead > 0.0 && !sequence_.nearest && slot_period_ > 0) {
            reference = first_tick_from(slot, slot_period_, reference);
        }
        const double playing_t = t_at(slot, sequence_.frame_qpc, sequence_.lead);
        // Gliding, pictures come further apart than a slot and can step over t = 1. A sequence with pictures shown still
        // shows its frame, up to half a step past it: replaced, the frame would be walked unseen, as long as a picture,
        // and nothing shown for twice that.
        const bool edge_slot =
            sequence_.active && playing_t >= frame_edge() &&
            ((sequence_.nearest && playing_t < 1.0 + sequence_.lead) ||
             (glides_ && sequence_.next != 0u && playing_t < kGlideFrameLate));
        // A playing sequence with no generated pictures shows nothing before its frame: replaced at its slot it is never
        // seen. Its frame shows first, and the waiting one begins at the next slot. Replaced, a slot clock on the frames'
        // own anchor (begin_waiting) whose ticks fall after the next list's reference replaced every sequence unseen
        // while the game went on (G10.5m: 2.5 s with no picture at 120 Hz, the cadence guard at no in-between pictures,
        // 150 of 155 sequences superseded; the [schedule] line showed t 1.16 to 1.21 of a sequence never shown). The same
        // holds with generated pictures asked for where the GPU is behind (frame_owed).
        const bool past = t_at(slot, reference, sequence_.lead) > 1e-3;
        const bool owed = frame_owed();
        if (!flush && past && owed && sequence_.generated != 0u) {
            behind_ = kBehindSequences;
        }
        if (flush || !sequence_.active || (!owed && !edge_slot && past)) {
            picture.kind = SchedulePicture::Kind::Begin;
            picture.slot = slot;
            picture.flush = flush;
            return picture;
        }
    }
    const double t = t_at(slot, sequence_.frame_qpc, sequence_.lead);
    if (!flush && t <= 0.0 && sequence_.generated != 0u) {
        // A slot at or before the reference with no sequence before it to show: it waits, the display showing the
        // picture before (t = 0 is that picture again). The slot clock moves to the first slot past the reference.
        const std::int64_t zero =
            sequence_.frame_qpc -
            static_cast<std::int64_t>(std::llround(sequence_.lead * static_cast<double>(frequency_) / kGameStepRate));
        if (unbounded_) {
            slot_due_ = zero + 1;
            ++counts_.waited_slots;
        } else {
            const std::int64_t waited = std::max<std::int64_t>(1, (zero - slot) / slot_step() + 1);
            slot_due_ = slot + waited * slot_step();
            counts_.waited_slots += static_cast<std::uint64_t>(waited);
        }
        return picture;
    }
    if (!flush && unbounded_) {
        slot_due_ = now;
        ++arbiter_.slots;
    } else if (!flush) {
        slot_due_ = slot + slot_step();
        ++arbiter_.slots;
        // A stall skips the slots it missed instead of bunching them (with a display model: whose start it missed; where
        // a queue paces the presents, those a present made then can no longer reach, above).
        if (!queued && now >= slot_due()) {
            const std::int64_t missed = (now - slot_due()) / slot_step() + 1;
            counts_.late_slots += static_cast<std::uint64_t>(missed);
            arbiter_.late += static_cast<std::uint64_t>(missed);
            slot_due_ += missed * slot_step();
        }
    }
    picture.slot = slot;
    if (!flush) {
        last_slot_ = slot;
    }
    drawn_leads_[drawn_next_] = {slot, display_lead_};
    drawn_next_ = (drawn_next_ + 1u) % drawn_leads_.size();
    picture.t = std::max(0.0, t);  // 0 or below only for a frame shown at once (flush, no generated pictures)
    picture.flush = flush;
    // Generated pictures until t reaches the frame's edge (frame_edge: t = 1, or the slot nearest it) or the next game
    // frame replaces the sequence: no count bounds them.
    if (!flush && t < frame_edge() && sequence_.generated != 0u) {
        picture.kind = SchedulePicture::Kind::Generated;
        return picture;
    }
    sequence_.active = false;
    picture.kind = SchedulePicture::Kind::Frame;
    return picture;
}

void FrameSchedule::generated_drawn(std::uint64_t spent, bool presented) noexcept {
    generated_spent_ += spent;
    arbiter_.spent += spent;
    ++arbiter_.drawn;
    const std::int64_t slot = slot_period_ > 0 ? slot_period_ : frequency_ / kGameStepsPerSecond;
    if (static_cast<double>(spent) > PresentDepth::kTightShare * static_cast<double>(slot)) {
        ++arbiter_.tight;
    }
    if (presented) {
        ++presented_total_;
    }
    ++sequence_.next;
}

void FrameSchedule::frame_alone(std::int64_t now, std::uint64_t spent, std::uint64_t game_waited, double rate) {
    Arbiter& a = arbiter_;
    ++a.slots;
    a.spent += spent;
    ++a.drawn;
    // No rate shows more pictures than the game makes steps.
    const double pictures = std::isfinite(rate) && rate > 0.0 ? std::min(rate, kGameStepRate) : kGameStepRate;
    a.alone_period = std::max<std::int64_t>(1, std::llround(static_cast<double>(frequency_) / pictures));
    if (static_cast<double>(spent) > PresentDepth::kTightShare * static_cast<double>(a.alone_period)) {
        ++a.tight;
    }
    unsigned late = 0u;
    if (display_.late_presents(late)) {
        a.late += late;
    } else if (a.alone_last != 0 && now > a.alone_last && game_waited >= a.alone_waited) {
        const std::int64_t busy = now - a.alone_last - static_cast<std::int64_t>(game_waited - a.alone_waited);
        a.alone_over += std::min(busy - a.alone_period, a.alone_period);
    }
    a.alone_last = now;
    a.alone_waited = game_waited;
    old_path_ = display_.old_governors();
    if (old_path_) {
        return;
    }
    double asked = rate;
    (void)arbiter(asked, false, now);
    display_.set_resolution_budget(std::isfinite(rate) && rate > 0.0 ? 1000.0 / rate * a.pressure : 0.0);
}

// Only within a sequence: the next sequence starts its slots at the vblank nearest its frame (begin_waiting).
void FrameSchedule::skip_slot() noexcept {
    if (slot_period_ > 0) {
        slot_due_ += slot_period_;
    }
}

// The picture walked before, on this pair's clock: motion to it is what the upscaler and the motion targets see.
// Anything else (a frame presented alone, a cut, skipped lists) starts the upscaler's history again. A few sequences that
// passed with no picture walked (the machine had no time for them) are no reason to: the picture before is the same.
ScheduleWalk FrameSchedule::walk_time(const void* list, const void* before, bool cut, float t, bool count, float span) {
    ScheduleWalk walk;
    walk.t = t;
    walk.t_prev = t;
    const bool walked_before = shown_list_ != nullptr && shown_list_ == before && !cut;
    if (shown_list_ == list && shown_serial_ == serial_ && shown_t_ < t) {
        walk.t_prev = shown_t_;
    } else if (shown_t_ >= 1.0f && walked_before) {
        walk.t_prev = 0.0f;
    } else if (walked_before && serial_ - shown_serial_ <= kMostStepsApart) {
        walk.t_prev = (shown_t_ - 1.0f) * span;
        counts_.history_carried += count ? 1u : 0u;
    } else {
        walk.reset = true;
        counts_.history_resets += count ? 1u : 0u;
    }
    return walk;
}

void FrameSchedule::walked(const void* list, float t) noexcept {
    shown_serial_ = serial_;
    shown_t_ = t;
    shown_list_ = list;
}

ScheduleCounts FrameSchedule::take_counts() noexcept {
    return std::exchange(counts_, ScheduleCounts{});
}

}  // namespace galaxy::render
