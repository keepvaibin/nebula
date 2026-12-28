#pragma once
// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only

// What Nebula draws past the console's picture, held to the GPU's budget (G10.15): what the camera sees past its actor's
// distance in the level (NEBULA_ITEM_FAR: past its running distance; the console drew none of it). Level 0 draws it all;
// each level after leaves out the far scenery that stands smaller on the picture, and the last nothing larger than 16
// pixels: a player must never see a house, a flower bed or a planet's trees go because the GPU is busy. (Until 2.0.0 the
// levels went on to 32 and 64 pixels and then all of it, so a slow GPU showed a world that ended at 100 metres.) The
// game's own lists are never cut, and no level changes a surface's shape: the curved surfaces'
// refined triangles are the mesh at every level (audit 02 2.7), in the raster and the tracer alike, so the two always
// stand on one surface and the budget is met by the resolution and by what draws no shape. Pure: the renderer feeds it once a picture with the scene's GPU
// time, the picture's budget and the time since the picture before (DynamicResolution, which spends this first and the
// resolution after it).
//
// The waits are dynamic resolution's (resolution_governor.h): a number of pictures and a time each.

#include <cstdint>
#include <limits>

namespace galaxy::render {

// By level: far scenery is drawn where its bound spans this many pixels or more on the picture shown. Level 0 draws
// everything (0: every far object): a budget that affords it shows the picture as before the levels (G10.15's proof: the
// PC's approved pictures bit for bit).
// What the GPU lacks past the last level, the resolution gives (DynamicResolution).
inline constexpr float kDetailFarPixels[] = {0.0f, 4.0f, 8.0f, 16.0f};
inline constexpr unsigned kDetailLevelCount = sizeof(kDetailFarPixels) / sizeof(kDetailFarPixels[0]);
inline constexpr float kDetailLargestLeftOut = 16.0f;
[[nodiscard]] constexpr bool detail_keeps_what_is_seen() noexcept {
    for (const float t : kDetailFarPixels) {
        if (!(t <= kDetailLargestLeftOut)) {
            return false;
        }
    }
    return true;
}
static_assert(detail_keeps_what_is_seen(), "no detail level may leave out far scenery of more than 16 pixels");
// The curved surfaces' refinement by level: 0 at every one (detail_share's "all"), so every level refines every curved
// mesh whole. A level that dropped refined triangles would draw plain facets where the tracer's structures and the
// visibility buffer hold the round shape (the black diamonds, hexagons and neon grass of audit 02 1.2-1.3).
inline constexpr float kDetailRefinePixels[] = {0.0f, 0.0f, 0.0f, 0.0f};
static_assert(sizeof(kDetailRefinePixels) == sizeof(kDetailFarPixels), "one refine threshold a level");
[[nodiscard]] constexpr bool detail_keeps_shape() noexcept {
    for (const float t : kDetailRefinePixels) {
        if (t != 0.0f) {
            return false;
        }
    }
    return true;
}
static_assert(detail_keeps_shape(), "no detail level may drop a curved surface's refined triangles (audit 02 2.7)");

// No pop: what a level leaves out fades over a band of sizes, from its threshold to twice it, and a level change
// eases from the old level's fades to the new one's over kDetailFadeMs; the governor's hold after a change
// (DetailGovernor::kSettleMs) is no shorter, so a fade ends before the level may move again.
inline constexpr double kDetailFadeMs = 200.0;

// The share (0 to 1) of what a level keeps of a measure (a far object's span in pixels, a curved mesh's bow in pixels):
// none under the threshold, all from twice it, linear between; all at a level of 0, none at the last (infinite). An
// infinite measure (an object that cannot be sized) is kept at every level but the last.
[[nodiscard]] inline float detail_share(const float (&thresholds)[kDetailLevelCount], float measure, unsigned level) noexcept {
    const float t = thresholds[level < kDetailLevelCount ? level : kDetailLevelCount - 1u];
    if (!(t > 0.0f)) {
        return 1.0f;
    }
    if (!(t < std::numeric_limits<float>::infinity())) {
        return 0.0f;
    }
    if (!(measure > t)) {
        return 0.0f;  // NaN too
    }
    const float share = (measure - t) / t;
    return share < 1.0f ? share : 1.0f;
}
// The share as the level eases (`eased`: a level and the part of the way to the next one, 0 to kDetailLevelCount - 1).
[[nodiscard]] inline float eased_detail_share(const float (&thresholds)[kDetailLevelCount], float measure, float eased) noexcept {
    const float top = static_cast<float>(kDetailLevelCount - 1u);
    eased = eased > 0.0f ? (eased < top ? eased : top) : 0.0f;
    const auto low = static_cast<unsigned>(eased);
    const float part = eased - static_cast<float>(low);
    const float from = detail_share(thresholds, measure, low);
    return part > 0.0f ? from + (detail_share(thresholds, measure, low + 1u) - from) * part : from;
}
// The fade is a blue-noise stipple the stencil holds (core/fade_stencil.h): kFadeSteps steps, a pixel of step p drawn where
// the draw's fade is above p. A share as the draw's fade: kFadeSteps whole, 0 none; between, the nearest step but never all or none
// (a fading draw keeps some pixels until its share is 0 and leaves some out until it is 1).
inline constexpr unsigned kFadeSteps = 16u;
[[nodiscard]] inline unsigned detail_fade(float share) noexcept {
    if (!(share > 0.0f)) {
        return 0u;
    }
    if (!(share < 1.0f)) {
        return kFadeSteps;
    }
    const auto step = static_cast<unsigned>(share * static_cast<float>(kFadeSteps) + 0.5f);
    return step < 1u ? 1u : (step > kFadeSteps - 1u ? kFadeSteps - 1u : step);
}
// The deepest level the governor may reach. While the tracer runs it is level 0: all of the far scenery is drawn, whole. A
// level thins it by a stipple (kFadeSteps), and an object between a level's size and twice that stood stippled for as
// long as the GPU was over its budget: no part of the traced picture may be a pattern of pixels. Nor did the levels
// help there: of the traced plays of 12-22 that went down all four, none got faster (15.0, 15.1, 15.1 and 15.0 ms before
// each step of one of them), for the time is the rays'. The resolution answers for the budget. Refinement is not a level's
// at all (kDetailRefinePixels).
inline constexpr unsigned kDetailDeepestTraced = 0u;
[[nodiscard]] constexpr unsigned detail_deepest_level(bool traced) noexcept {
    return traced ? kDetailDeepestTraced : kDetailLevelCount - 1u;
}

// The far scenery governor runs at RenderConfig::draw_distance Auto and follows the budget; else it holds level 0 (every
// far object the game sends is drawn, whatever the GPU's time). Neither lets an actor show its distance model ("<name>Low",
// NEBULA_OPTION_DISTANCE_MODELS; most are whole planets): 2.0.0 did at its last level, a change the player sees, for
// almost nothing (12-26, three stages: 1.6 % of the GPU's time at most on an RTX 5090, 0.3 % of the frame rate on a
// Mali-G52). They stand in for --diagnostics distance-models alone (host_main.cpp).
[[nodiscard]] constexpr bool detail_allows_distance_models(bool /*governor_auto*/, float /*eased*/) noexcept { return false; }

// On a phone a far object is drawn whole or left out, cut at half its share: a fading form is a pipeline of its own, and a
// Mali takes tens of milliseconds to compile each one in play.
#if defined(__ANDROID__)
inline constexpr bool kFarFadesCut = true;
#else
inline constexpr bool kFarFadesCut = false;
#endif
[[nodiscard]] constexpr unsigned cut_fade(unsigned fade) noexcept { return fade * 2u >= kFadeSteps ? kFadeSteps : 0u; }

// A far object spanning fewer pixels than this keeps its plain mesh while nothing traces: its refined triangles move the
// outline by under a pixel there. A larger one keeps the refined mesh, so no visible outline changes where it comes near.
inline constexpr float kFarRefinePixels = 32.0f;

// The eased level after `ms` towards `level`, at one level each kDetailFadeMs.
[[nodiscard]] inline float ease_detail_level(float eased, unsigned level, double ms) noexcept {
    const float step = static_cast<float>((ms > 0.0 ? ms : 0.0) / kDetailFadeMs);
    const auto target = static_cast<float>(level);
    return eased < target ? (eased + step < target ? eased + step : target)
                          : (eased - step > target ? eased - step : target);
}

class DetailGovernor {
public:
    static constexpr unsigned kSettlePictures = 20u;
    static constexpr double kSettleMs = 200.0;
    static_assert(kSettleMs >= kDetailFadeMs, "a level's fade ends before the level may change again");
    static constexpr unsigned kOverPictures = 3u;
    static constexpr double kOverMs = 50.0;
    static constexpr unsigned kRoomPictures = 60u;
    static constexpr double kRoomMs = 1000.0;
    static constexpr double kDoubtMs = 20000.0;
    static constexpr double kMostDoubtMs = 640000.0;
    static constexpr double kTryMs = 60000.0;

    // One picture (gpu_ms the scene's, budget_ms the picture's, picture_ms the time since the last). `may_rise`: the
    // resolution is whole (dynamic resolution gives its pixels back before this draws more). Returns the level.
    unsigned update(double gpu_ms, double budget_ms, double picture_ms, bool may_rise) noexcept {
        const double elapsed = picture_ms > 0.0 ? picture_ms : 0.0;
        if (trying_ && (try_ms_ += elapsed) >= kTryMs) {
            trying_ = false;
            doubt_ms_ = kDoubtMs;  // it held
        }
        if (since_change_.pictures < kSettlePictures || since_change_.ms < kSettleMs) {
            since_change_.add(elapsed);
            return level_;
        }
        if (!(gpu_ms > 0.0) || !(budget_ms > 0.0)) {
            over_ = room_ = calm_ = {};
            return level_;
        }
        if (measuring_) {
            // The first settled time at a level reached going down: what the level before cost more.
            measuring_ = false;
            saved_[level_] = saved_ms_ > gpu_ms ? saved_ms_ - gpu_ms : 0.0;
        }
        if (gpu_ms > 0.9 * budget_ms) {
            room_ = calm_ = {};
            over_.add(elapsed);
            if (over_.pictures >= kOverPictures && over_.ms >= kOverMs && level_ < deepest_) {
                saved_ms_ = gpu_ms;
                measuring_ = true;
                if (trying_) {
                    trying_ = false;
                    doubt_ms_ = doubt_ms_ < kMostDoubtMs ? 2.0 * doubt_ms_ : kMostDoubtMs;
                }
                change(level_ + 1u);
            }
            return level_;
        }
        over_ = {};
        // Up: one level, once this time and what the level above cost when it was left (none known: a tenth of the budget)
        // have stayed under 75 % of the budget.
        const double least = 0.1 * budget_ms;
        const double known = saved_[level_];
        const bool room = gpu_ms + (known > 0.0 ? known : least) < 0.75 * budget_ms;
        // That cost is what the picture's time fell by. Where the scene itself grew lighter just then (a load that ended, a
        // door that closed) the fall was the scene's, and by it no level would ever come back: until 2.0.0 the far scenery
        // then stayed away for as long as the game ran. So a cost that alone holds a level back is doubted after a long
        // calm: every cost is forgotten and the level tried. A try that is over the budget again within a minute was no
        // mistake, and the next one waits twice as long.
        const bool calm = gpu_ms + least < 0.75 * budget_ms;
        if (level_ > 0u && may_rise && room) {
            room_.add(elapsed);
        } else {
            room_ = {};
        }
        if (level_ > 0u && may_rise && calm) {
            calm_.add(elapsed);
        } else {
            calm_ = {};
        }
        if (room_.pictures >= kRoomPictures && room_.ms >= kRoomMs) {
            change(level_ - 1u);
        } else if (calm_.pictures >= kRoomPictures && calm_.ms >= doubt_ms_) {
            for (double& saved : saved_) {
                saved = 0.0;
            }
            try_ms_ = 0.0;
            trying_ = true;
            change(level_ - 1u);
        }
        return level_;
    }
    void reset() noexcept {
        level_ = 0u;
        since_change_ = over_ = room_ = calm_ = {};
        measuring_ = trying_ = false;
        doubt_ms_ = kDoubtMs;
        for (double& saved : saved_) {
            saved = 0.0;
        }
    }
    // A test's level (--diagnostics detail-steps, a run of fixed steps), never past the deepest; the measurements start
    // again.
    void set_level(unsigned level) noexcept {
        const unsigned held = level < deepest_ ? level : deepest_;
        if (held != level_) {
            measuring_ = false;
            change(held);
        }
    }
    // The deepest level it may reach (detail_deepest_level). A level past it is left at once, without the settle wait:
    // the picture must not stand on a surface the tracer does not hold for even one more frame.
    void set_deepest(unsigned deepest) noexcept {
        deepest_ = deepest < kDetailLevelCount ? deepest : kDetailLevelCount - 1u;
        if (level_ > deepest_) {
            measuring_ = false;
            change(deepest_);
        }
    }
    [[nodiscard]] unsigned deepest() const noexcept { return deepest_; }
    [[nodiscard]] unsigned level() const noexcept { return level_; }
    // At the deepest level it may reach: the resolution answers for what is left over (DynamicResolution).
    [[nodiscard]] bool lowest() const noexcept { return level_ == deepest_; }

private:
    struct Run {
        unsigned pictures = 0u;
        double ms = 0.0;
        void add(double elapsed) noexcept {
            pictures = pictures < 0xFFFFFFFFu ? pictures + 1u : pictures;
            ms += elapsed;
        }
    };
    void change(unsigned level) noexcept {
        level_ = level;
        since_change_ = over_ = room_ = calm_ = {};
    }
    unsigned level_ = 0u;
    unsigned deepest_ = kDetailLevelCount - 1u;
    Run since_change_;
    Run over_;
    Run room_;
    Run calm_;
    bool measuring_ = false;
    double saved_ms_ = 0.0;
    double saved_[kDetailLevelCount]{};  // by level: the GPU ms the level above it cost more, as measured going down
    bool trying_ = false;  // a level came back against its measured cost less than kTryMs ago
    double try_ms_ = 0.0;
    double doubt_ms_ = kDoubtMs;  // the calm after which a measured cost is doubted
};

}  // namespace galaxy::render
