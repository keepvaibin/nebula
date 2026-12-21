// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game step's start within a display slot, where the step waits for its vsync (Linux, Android, Apple: sdl_host.h
// wait_display_frame). Windows' host clock has its own (frame_phase.h FramePhase); this is the same rule for a step woken
// at its slot. The slot's picture is asked to show a lead after the slot (the present depth: a refresh at least, and
// render/present_slots.h kLeastDepthNs), and a step that starts at its slot reads its input that whole lead before the
// picture shows. Held as late as its work and the compositor's latch allow, the step reads the freshest input the picture
// can show; the step's moment stays its slot, so the game's time and the picture's place are untouched.
#pragma once

#include <algorithm>
#include <cstdint>

namespace galaxy::math {

class SlotPhase {
public:
    // Before the picture's refresh: the compositor latches a frame this long before it (Android's SurfaceFlinger wakes
    // its app phase a few milliseconds early, a Linux compositor its repaint), and a margin over it to be sure.
    static constexpr std::int64_t kLatchNs = 4'000'000;
    static constexpr std::int64_t kMarginNs = 1'500'000;
    // A step past its budget missed its picture: no hold for this many steps (10 s at 60 steps a second).
    static constexpr int kPlainSteps = 600;
    // The budget is held at the second longest work of the last kPeakSteps to twice that many steps (one long step
    // alone holds nothing), at least the latest step's, and falls only when that is kSettleNs under it.
    static constexpr int kPeakSteps = 300;
    static constexpr std::int64_t kSettleNs = 500'000;

    // The hold after the slot before the step starts (0: at once). `work_ns`: the last step's work, from its start (its
    // slot plus the hold it was given) to its list done (0: not known); `lead_ns`: the time from a slot to the refresh its
    // picture is asked for; `period_ns`: the time to the next slot; `in_between`: in-between pictures are on, whose
    // display lead takes the latency (a step held into it would starve the pictures between). The step always ends
    // kMarginNs before the next slot, so the steps' own clock never slips.
    [[nodiscard]] std::int64_t hold(std::int64_t work_ns, std::int64_t lead_ns, std::int64_t period_ns,
                                    bool in_between) noexcept {
        if (work_ns > 0 && work_ns < period_ns) {
            if (budget_ns_ != 0 && work_ns > budget_ns_) {
                // The step ran past its budget and its margin: its picture was late. Held steps stop for a while.
                plain_steps_ = kPlainSteps;
            } else if (plain_steps_ != 0) {
                --plain_steps_;
            }
            if (work_ns > peak_ns_) {
                again_ns_ = peak_ns_;
                peak_ns_ = work_ns;
            } else {
                again_ns_ = std::max(again_ns_, work_ns);
            }
            if (++peak_steps_ == kPeakSteps) {
                again_before_ns_ = again_ns_;
                peak_ns_ = again_ns_ = 0;
                peak_steps_ = 0;
            }
            const std::int64_t held = std::max({again_ns_, again_before_ns_, work_ns}) + kMarginNs;
            if (held > budget_ns_ || held < budget_ns_ - kSettleNs) budget_ns_ = held;
        } else if (work_ns >= period_ns) {
            // A step past its whole period (a stage loading) says nothing of play's work: no hold until it settles.
            plain_steps_ = kPlainSteps;
        }
        if (in_between || plain_steps_ != 0 || budget_ns_ == 0 || lead_ns <= 0 || period_ns <= 0) return 0;
        const std::int64_t by_picture = lead_ns - kLatchNs - budget_ns_;
        const std::int64_t by_slot = period_ns - kMarginNs - budget_ns_;
        return std::max<std::int64_t>(0, std::min(by_picture, by_slot));
    }
    [[nodiscard]] std::int64_t budget_ns() const noexcept { return budget_ns_; }
    [[nodiscard]] bool plain() const noexcept { return plain_steps_ != 0; }

    // The least lead of a slot's picture: the present depth's least (render/present_slots.h: one step's period, at least
    // `least_depth_ns`), in whole refreshes of `refresh_ns`. A larger depth (a late picture raises it) only leaves the
    // held step more room.
    [[nodiscard]] static std::int64_t least_lead(std::int64_t period_ns, std::int64_t least_depth_ns,
                                                 std::int64_t refresh_ns) noexcept {
        if (refresh_ns <= 0) return 0;
        const std::int64_t depth = std::max(period_ns, least_depth_ns);
        return (depth + refresh_ns - 1) / refresh_ns * refresh_ns;
    }

private:
    std::int64_t budget_ns_ = 0;  // 0: no work told yet
    int plain_steps_ = 0;
    std::int64_t peak_ns_ = 0;
    std::int64_t again_ns_ = 0;
    std::int64_t again_before_ns_ = 0;
    int peak_steps_ = 0;
};

}  // namespace galaxy::math
