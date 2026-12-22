// A controller's reports taken one after another: a few at a time, so one that sends thousands a second (a 1000 Hz pad after a
// stall, a fault in its firmware) never holds back the other controllers, the game's vibration or the worker's timers.
#pragma once

namespace galaxy::input {

// The most reports of one controller before the others have their turn.
inline constexpr int kReportBurst = 8;

// `next` reads and handles one report: false when none is waiting (or the controller is lost). True when the burst ended with
// reports perhaps still waiting: the caller comes back for them after the others.
template <class Next>
[[nodiscard]] bool take_report_burst(Next&& next) {
    for (int taken = 0; taken < kReportBurst; ++taken) {
        if (!next()) return false;
    }
    return true;
}

}  // namespace galaxy::input
