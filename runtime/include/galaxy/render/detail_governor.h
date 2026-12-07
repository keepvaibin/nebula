#pragma once
// SPDX-License-Identifier: GPL-3.0-only

// What Nebula draws past the console's picture, held to the GPU's budget (G10.15): what the camera sees past its actor's
// distance in the level (NEBULA_ITEM_FAR: past its running distance; the console drew none of it) and the refined
// triangles of curved surfaces (RenderCore::refine_share). Level 0 draws both whole; each level after leaves out the far
// scenery that stands smaller on the picture and refines only where the round shape stands off further; the last level
// draws the game's lists as the console did. The game's own lists are never cut. Pure: the renderer feeds it once a picture with the scene's GPU
// time, the picture's budget and the time since the picture before (DynamicResolution, which spends this first and the
// resolution after it).
//
// The waits are dynamic resolution's (resolution_governor.h): a number of pictures and a time each.

#include <cstdint>
#include <limits>

namespace galaxy::render {

// By level: far scenery is drawn where its bound spans this many pixels or more on the picture shown; curved surfaces are
// refined where the plain triangles stand this many pixels off the round shape or more.
// Level 0 draws everything (0: every far object, every curved surface refined): a budget that affords it shows the picture
// as before the levels (G10.15's proof: the PC's approved pictures bit for bit). The first cut is the half pixel.
inline constexpr float kDetailFarPixels[] = {0.0f, 4.0f, 8.0f, 16.0f, 32.0f, 64.0f, std::numeric_limits<float>::infinity()};
inline constexpr float kDetailRefinePixels[] = {0.0f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, std::numeric_limits<float>::infinity()};
inline constexpr unsigned kDetailLevelCount = sizeof(kDetailFarPixels) / sizeof(kDetailFarPixels[0]);
static_assert(sizeof(kDetailRefinePixels) == sizeof(kDetailFarPixels), "one refine threshold a level");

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
// The fade is a dither the stencil holds (core/fade_stencil.h): kFadeSteps steps, a pixel of step p drawn where the draw's
// fade is above p. A share as the draw's fade: kFadeSteps whole, 0 none; between, the nearest step but never all or none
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

    // One picture (gpu_ms the scene's, budget_ms the picture's, picture_ms the time since the last). `may_rise`: the
    // resolution is whole (dynamic resolution gives its pixels back before this draws more). Returns the level.
    unsigned update(double gpu_ms, double budget_ms, double picture_ms, bool may_rise) noexcept {
        const double elapsed = picture_ms > 0.0 ? picture_ms : 0.0;
        if (since_change_.pictures < kSettlePictures || since_change_.ms < kSettleMs) {
            since_change_.add(elapsed);
            return level_;
        }
        if (!(gpu_ms > 0.0) || !(budget_ms > 0.0)) {
            over_ = room_ = {};
            return level_;
        }
        if (measuring_) {
            // The first settled time at a level reached going down: what the level before cost more.
            measuring_ = false;
            saved_[level_] = saved_ms_ > gpu_ms ? saved_ms_ - gpu_ms : 0.0;
        }
        if (gpu_ms > 0.9 * budget_ms) {
            room_ = {};
            over_.add(elapsed);
            if (over_.pictures >= kOverPictures && over_.ms >= kOverMs && level_ + 1u < kDetailLevelCount) {
                saved_ms_ = gpu_ms;
                measuring_ = true;
                change(level_ + 1u);
            }
            return level_;
        }
        over_ = {};
        // Up: one level, once this time and what the level above cost when it was left (none known: a tenth of the budget)
        // have stayed under 75 % of the budget.
        const double back = level_ > 0u && saved_[level_] > 0.0 ? saved_[level_] : 0.1 * budget_ms;
        if (level_ > 0u && may_rise && gpu_ms + back < 0.75 * budget_ms) {
            room_.add(elapsed);
            if (room_.pictures >= kRoomPictures && room_.ms >= kRoomMs) {
                change(level_ - 1u);
            }
        } else {
            room_ = {};
        }
        return level_;
    }
    void reset() noexcept {
        level_ = 0u;
        since_change_ = over_ = room_ = {};
        measuring_ = false;
        for (double& saved : saved_) {
            saved = 0.0;
        }
    }
    // A test's level (--diagnostics detail-steps, a run of fixed steps); the measurements start again.
    void set_level(unsigned level) noexcept {
        const unsigned held = level < kDetailLevelCount ? level : kDetailLevelCount - 1u;
        if (held != level_) {
            measuring_ = false;
            change(held);
        }
    }
    [[nodiscard]] unsigned level() const noexcept { return level_; }
    [[nodiscard]] bool lowest() const noexcept { return level_ + 1u == kDetailLevelCount; }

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
        since_change_ = over_ = room_ = {};
    }
    unsigned level_ = 0u;
    Run since_change_;
    Run over_;
    Run room_;
    bool measuring_ = false;
    double saved_ms_ = 0.0;
    double saved_[kDetailLevelCount]{};  // by level: the GPU ms the level above it cost more, as measured going down
};

}  // namespace galaxy::render
