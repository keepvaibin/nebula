#pragma once

// Dynamic resolution's renderer side (RenderConfig::dynamic_resolution, resolution_governor.h). The scene targets are made
// once at the render size (the extent); each picture's 3D scene is drawn in the top-left rectangle of them that the
// governor's step gives, so a step change allocates nothing and waits for nothing. Every pass that reads a scene target
// reads that rectangle (its size, its texel limits); every picture the game is given holds the whole frame at the
// extent's size, so the game never sees the step.

#include "galaxy/launch_args.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/detail_governor.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/resolution_governor.h"
#include "galaxy/render/rt/rt_active.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace galaxy::render {

// What one scene picture's step reads besides the settings, the same on every renderer (dynamic_resolution_live.h
// gathers them live; a test gives its own).
struct ResolutionInputs {
    bool offered = false;          // the renderer draws the scene in a part of its targets (dynamic_resolution_offered)
    bool walk_resolution = false;  // --diagnostics resolution-steps
    bool walk_detail = false;      // --diagnostics detail-steps
    bool fixed_steps = false;      // a run of fixed steps (NEBULA_EXT_FIXED_STEPS): the detail is held
    bool log_steps = false;        // --diagnostics resolution-steps or present-stats: a line at each step change
    double refresh_hz = 0.0;       // the display's refresh
    double picture_ms = 0.0;       // the time since the picture before; 0: the clock's
};

// One picture's budget, ms: the period of the rate pictures are presented at, or for an unlimited rate the display's
// refresh (Unlimited draws as many pictures as the device makes; dynamic resolution keeps each within the display's
// period), and the game's step rate when neither is known.
[[nodiscard]] inline double resolution_budget_ms(double present_rate, double refresh_hz) noexcept {
    double rate = present_rate;
    if (!(rate > 0.0) || !std::isfinite(rate)) {
        rate = refresh_hz > 1.0 ? refresh_hz : kGameStepRate;
    }
    return 1000.0 / rate;
}

class DynamicResolution {
public:
    // Once a picture, before its scene. `on`: the setting, where the renderer offers it; `extent`: the size the scene
    // targets are made at; `floor`: the smallest share (sixteenths) the upscaler takes, 8 without one; `gpu_ms`: the
    // scene pictures' GPU time (the running average; 0 while none is measured); `budget_ms`: resolution_budget_ms, which
    // the picture arbiter's budget replaces where it gives one (present_clock.h g_resolution_budget_ms: the slot in use,
    // so the resolution and the in-between pictures answer to one budget, I-010). The step drawn is published for the
    // arbiter (g_resolution_sixteenths, g_resolution_floor). Returns the step's rectangle: `extent` itself while off.
    // The detail Nebula adds past the console's picture (DetailGovernor, G10.15) answers to the same budget whatever the
    // setting: it is spent first, and the resolution only once it is all spent; going up, the resolution comes back whole
    // first. Its level, eased over kDetailFadeMs, is published for the walk (g_detail_eased). While the tracer runs it stays
    // at kDetailDeepestTraced, every far object drawn whole, and the resolution answers alone.
    // `picture_ms`: the time since the picture before, 0 for the clock's.
    FrameMap update(bool on, const FrameMap& extent, unsigned floor, double gpu_ms, double budget_ms,
                    double picture_ms = 0.0) noexcept {
        const double measured = since_last_picture_ms();
        const FrameMap rect = choose(on, extent, floor, gpu_ms, budget_ms, picture_ms > 0.0 ? picture_ms : measured);
        g_resolution_sixteenths.store(sixteenths(), std::memory_order_relaxed);
        g_resolution_floor.store(lowest_sixteenths(), std::memory_order_relaxed);
        g_detail_eased.store(eased_, std::memory_order_relaxed);
        return rect;
    }
    // Once a scene picture, on every renderer: the setting, the far scenery governor and the present rate from `cfg`,
    // the switches from `inputs`. `frame` and `samplers` (the samplers made so far, so what a step adds shows) only
    // name the step in its log line. Returns the step's rectangle of `extent`.
    FrameMap picture_step(const RenderConfig& cfg, const ResolutionInputs& inputs, const FrameMap& extent,
                          unsigned floor, double gpu_ms, std::uint64_t frame, std::size_t samplers) noexcept {
        const unsigned before = sixteenths();
        const unsigned detail_before = detail_.level();
        g_scene_extent.store(std::uint64_t{extent.width} << 32u | extent.height, std::memory_order_relaxed);
        set_detail_auto(cfg.draw_distance == DrawDistance::Auto);
        set_detail_walk(inputs.walk_detail, inputs.fixed_steps);
        set_walk(inputs.offered && inputs.walk_resolution);
        const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, inputs.refresh_hz);
        rate_unlimited_ = !(rate > 0.0) || !std::isfinite(rate);
        const FrameMap rect = update(cfg.dynamic_resolution && inputs.offered, extent, floor, gpu_ms,
                                     resolution_budget_ms(rate, inputs.refresh_hz), inputs.picture_ms);
        if (inputs.log_steps && sixteenths() != before) {
            std::fprintf(stderr, "[dynres] frame %llu: %u/16, %ux%u of %ux%u (floor %u/16), samplers %zu\n",
                         static_cast<unsigned long long>(frame), sixteenths(), rect.width, rect.height, extent.width,
                         extent.height, lowest_sixteenths(), samplers);
        }
        // Each change of the far scenery level, said (gold6 playtest: a level change in play was not in the log, so a pulse
        // could not be laid beside it): the first kDetailLines, then every kDetailLines-th, with the GPU time it answered.
        if (detail_.level() != detail_before) {
            if (const unsigned said = detail_lines_++; said < kDetailLines || said % kDetailLines == 0u) {
                std::fprintf(stderr, "[detail] frame %llu: far scenery level %u -> %u (scene GPU %.2f ms of a %.2f ms budget, the %s; "
                                     "deepest %u%s; change %u)\n",
                             static_cast<unsigned long long>(frame), detail_before, detail_.level(), gpu_ms, budget_used_ms_,
                             budget_from_arbiter_ ? "picture arbiter's" : "present rate's", detail_.deepest(),
                             detail_walk_ ? ", walked" : "", said + 1u);
            }
        }
        return rect;
    }
    // The far scenery level changes said so far ([detail] lines; the tests).
    [[nodiscard]] unsigned detail_changes() const noexcept { return detail_lines_; }
    [[nodiscard]] unsigned detail_level() const noexcept { return detail_.level(); }
    [[nodiscard]] float detail_eased() const noexcept { return eased_; }
    // --diagnostics resolution-steps: on whatever the setting, walking the steps (update) instead of following the GPU.
    void set_walk(bool walk) noexcept { walk_ = walk; }
    // --diagnostics detail-steps: the detail level walks every level and back (update) instead of following the GPU. A run
    // of fixed steps (`held`) holds all of it unless the walk is asked for: its pictures repeat on every machine.
    void set_detail_walk(bool walk, bool held) noexcept {
        detail_walk_ = walk;
        detail_held_ = held && !walk;
    }
    // The far scenery governor (RenderConfig::draw_distance Auto): off holds the detail at level 0, every far object
    // drawn whatever the GPU's time; the resolution alone answers to the budget.
    void set_detail_auto(bool on) noexcept { detail_auto_ = on; }
    [[nodiscard]] bool detail_auto() const noexcept { return detail_auto_; }
    // The step's rectangle of the extent (the extent while off).
    [[nodiscard]] FrameMap rectangle() const noexcept {
        if (!on_) {
            return extent_;
        }
        const auto [width, height] = resolution_rectangle(extent_.width, extent_.height, governor_.sixteenths());
        return FrameMap(width, height);
    }
    [[nodiscard]] bool on() const noexcept { return on_; }
    [[nodiscard]] unsigned sixteenths() const noexcept { return on_ ? governor_.sixteenths() : 16u; }
    // The smallest step the rectangle may take (16 while off): what the passes' images are made for.
    [[nodiscard]] unsigned lowest_sixteenths() const noexcept { return on_ ? governor_.floor_sixteenths() : 16u; }

private:
    double since_last_picture_ms() noexcept {
        const std::int64_t now = qpc_now();
        const double ms =
            last_qpc_ != 0 ? static_cast<double>(now - last_qpc_) * 1000.0 / static_cast<double>(qpc_frequency()) : 0.0;
        last_qpc_ = now;
        return ms;
    }

    FrameMap choose(bool on, const FrameMap& extent, unsigned floor, double gpu_ms, double budget_ms,
                    double picture_ms) noexcept {
        const double arbiter_ms = g_resolution_budget_ms.load(std::memory_order_relaxed);
        // At an unlimited rate the arbiter's slot is as short as the GPU can make it: every GPU is always over that, and the
        // far scenery would be thinned for good on the fastest computer there is. There the detail answers to the budget
        // given, the display's refresh, and the resolution goes on answering to the arbiter's by itself.
        const double detail_ms = arbiter_ms > 0.0 && !(rate_unlimited_ && arbiter_ms < budget_ms) ? arbiter_ms : budget_ms;
        if (arbiter_ms > 0.0) {
            budget_ms = arbiter_ms;
        }
        const bool apart = detail_ms > budget_ms;
        budget_used_ms_ = detail_ms;  // the [detail] line's
        budget_from_arbiter_ = arbiter_ms > 0.0 && !apart;
        // The arbiter's ceiling (G10.9: Android's battery game mode): under 16 the share is held there even with dynamic
        // resolution off, where the GPU's time then moves nothing.
        const unsigned ceiling = g_resolution_ceiling.load(std::memory_order_relaxed);
        const bool held = ceiling < 16u;
        const bool follows = on && !walk_;  // the resolution follows the GPU's time
        if (!(on || walk_ || held) || extent.empty()) {
            on_ = false;
            follow_detail(gpu_ms, detail_ms, picture_ms, true);
            return extent;
        }
        if (!on_ || extent != extent_) {
            // Turned on, or a new render size: from the whole of it.
            governor_.reset();
            on_ = true;
            extent_ = extent;
        }
        governor_.set_floor(floor);
        governor_.set_ceiling(ceiling);
        // Detail first: it moves while the resolution stands at its ceiling (the whole of what it may draw); below the
        // ceiling the detail leaves out all it ever does (DetailGovernor::lowest) and no level comes back before the
        // resolution has.
        follow_detail(gpu_ms, detail_ms, picture_ms, !follows || apart || governor_.step() == governor_.highest_step());
        if (!on && !walk_) {
            governor_.set_step(governor_.highest_step());  // held at the ceiling alone
        } else if (walk_) {
            // Down every step the floor allows and back up, kResolutionStepsPictures scene pictures each.
            const std::uint64_t lowest = governor_.lowest_step();
            const std::uint64_t phase = lowest != 0u ? (walked_++ / kResolutionStepsPictures) % (2u * lowest) : 0u;
            governor_.set_step(static_cast<unsigned>(phase <= lowest ? phase : 2u * lowest - phase));
        } else if (apart || detail_.lowest() || detail_off()) {
            (void)governor_.update(gpu_ms, budget_ms, picture_ms);
        }
        return rectangle();
    }

    // The player turned the far scenery governor off: the detail stays at level 0 and the resolution alone answers to the
    // budget. (A run of fixed steps holds both; a detail walk walks the detail.)
    [[nodiscard]] bool detail_off() const noexcept { return !detail_auto_ && !detail_walk_ && !detail_held_; }

    void follow_detail(double gpu_ms, double budget_ms, double picture_ms, bool may_rise) noexcept {
        // While the tracer runs all of the scenery is drawn (detail_deepest_level): a level thins it by a stipple.
        detail_.set_deepest(detail_deepest_level(rt::rt_active()));
        if (detail_held_ || (!detail_auto_ && !detail_walk_)) {
            detail_.set_level(0u);
            eased_ = 0.0f;
            return;
        }
        if (detail_walk_) {
            constexpr std::uint64_t kLast = kDetailLevelCount - 1u;
            const std::uint64_t phase = (detail_walked_++ / kResolutionStepsPictures) % (2u * kLast);
            detail_.set_level(static_cast<unsigned>(phase <= kLast ? phase : 2u * kLast - phase));
        } else {
            (void)detail_.update(gpu_ms, budget_ms, picture_ms, may_rise);
        }
        eased_ = ease_detail_level(eased_, detail_.level(), picture_ms);
        // A limit that just came in is not eased into: the drawn level is past it no longer from this picture on.
        const auto deepest = static_cast<float>(detail_.deepest());
        eased_ = eased_ < deepest ? eased_ : deepest;
    }

    static constexpr unsigned kDetailLines = 64u;
    ResolutionGovernor governor_;
    DetailGovernor detail_;
    unsigned detail_lines_ = 0u;
    double budget_used_ms_ = 0.0;       // the budget the last picture's choice used
    bool budget_from_arbiter_ = false;  // the picture arbiter's (present_clock.h g_resolution_budget_ms)
    bool rate_unlimited_ = false;       // no rate is set: as many pictures as the device makes
    FrameMap extent_{};
    bool on_ = false;
    bool walk_ = false;
    std::uint64_t walked_ = 0u;  // scene pictures since the walk began
    bool detail_walk_ = false;
    bool detail_held_ = false;
    bool detail_auto_ = true;
    std::uint64_t detail_walked_ = 0u;
    float eased_ = 0.0f;  // the level as the walk draws it: towards detail_.level() at one level each kDetailFadeMs
    std::int64_t last_qpc_ = 0;
};

}  // namespace galaxy::render
