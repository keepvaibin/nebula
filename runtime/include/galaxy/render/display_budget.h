#pragma once

// When a display's picture may be drawn (svc.display): from what the main screen leaves of the graphics card's time and of
// the render thread's, never from what it needs. No device, no clock of its own; render thread.
//
// Each main step earns the displays what it left of its period (up to kShare of it); a picture costs what the last ones of
// that display took. A display that got none for kStarved is drawn once all the same, so a card with nothing to spare
// still shows something there: four pictures a second.

#include <algorithm>
#include <cstdint>

namespace galaxy::render {

class DisplayBudget {
public:
    static constexpr double kShare = 0.92;          // of a step: the rest is the main screen's own unevenness
    static constexpr double kStarvedMs = 250.0;
    static constexpr double kFirstCostMs = 2.0;     // a display's first picture, before one was measured
    static constexpr double kEarnedMost = 2.0;      // steps saved up at most
    // Between a walk's expected end and the main screen's next slot: the same part of a slot at every rate, so a display
    // also gets its pictures beside a main screen of 240 a second, and no more than a slow wake takes.
    static constexpr double kMarginMs = 1.5;
    static constexpr double kMarginShare = 0.15;
    // What `slot_ms` is with an unlimited rate: every picture of the main screen starts as the one before ends. There is no
    // slot to miss and the card always has some frames waiting, so only the card's time decides.
    static constexpr double kUnlimited = 0.0;

    // A main step was drawn: `period_ms` between two of them, `main_ms` the card's time for all the main screen's pictures
    // of one (0: not measured; the whole share is then the displays').
    void main_step(double period_ms, double main_ms) noexcept {
        const double share = period_ms * kShare;
        earned_ms_ = std::min(earned_ms_ + std::max(0.0, share - main_ms), share * kEarnedMost);
    }

    // Whether a picture may be drawn now. `cost_ms`: the card's time of the display's last ones (0: not measured yet);
    // `walk_ms`: the render thread's; `left_ms`: until the main screen's next slot (below 0: none waits); `behind`: frames
    // given to the card and not finished; `since_ms`: since the display's last picture; `slot_ms`: the main screen's slot.
    [[nodiscard]] bool may_draw(double cost_ms, double walk_ms, double left_ms, std::uint64_t behind, double since_ms,
                                double slot_ms) const noexcept {
        if (starved(since_ms)) {
            return true;
        }
        if (slot_ms != kUnlimited && (behind > 1u || (left_ms >= 0.0 && left_ms < walk_ms + std::min(kMarginMs, slot_ms * kMarginShare)))) {
            return false;
        }
        return earned_ms_ >= (cost_ms > 0.0 ? cost_ms : kFirstCostMs);
    }
    [[nodiscard]] static constexpr bool starved(double since_ms) noexcept { return since_ms >= kStarvedMs; }

    void drawn(double cost_ms) noexcept { earned_ms_ = std::max(0.0, earned_ms_ - (cost_ms > 0.0 ? cost_ms : kFirstCostMs)); }

    // A measure moved a tenth of the way by each new one, the first taken as it is (as FrameGpuTime's).
    static void smooth(double& kept, double now) noexcept { kept = kept == 0.0 ? now : kept + (now - kept) * 0.1; }

private:
    double earned_ms_ = 0.0;
};

}  // namespace galaxy::render
