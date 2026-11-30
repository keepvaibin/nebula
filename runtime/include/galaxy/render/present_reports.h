#pragma once

#include <array>
#include <cstdint>

// Which display reports a swap chain is paced by (G10.14c), chosen by what the device and the surface take, never by a
// device list: present timing (VK_EXT_present_timing) where it is there and its reports are sound, else display timing
// (VK_GOOGLE_display_timing), else none, where pictures are paced by present wait or the frame fences.
//
// Present timing's reports are trusted only while they come and agree with the runtime's clock. A swap chain whose
// first timed present has no complete report within a second, whose stage times fall outside their presents' own
// moments (before the present was queued, or after the report was read), or whose clock's calibration does not move
// with the runtime's clock is refused for the rest of the run: its times are no longer asked or read, while its present
// ids still let present wait 2 hold each frame to the last one shown (a device with no present wait of its own lost
// 3.5 steps a second when the swap chain was made without them: A-014). Measured on a phone (A-013, 11-29): its reports
// came, but every one in a second mapped to about the same moment and the next second's a second later, a jump of
// 1.02 s at each calibration.
namespace galaxy::render {

enum class DisplayReports : std::uint8_t { kPresentTiming, kDisplayTiming, kNone };

[[nodiscard]] constexpr DisplayReports choose_display_reports(bool present_timing, bool display_timing,
                                                              bool present_timing_refused) noexcept {
    return present_timing && !present_timing_refused ? DisplayReports::kPresentTiming
           : display_timing                          ? DisplayReports::kDisplayTiming
                                                     : DisplayReports::kNone;
}

[[nodiscard]] constexpr const char* display_reports_name(DisplayReports reports) noexcept {
    return reports == DisplayReports::kPresentTiming   ? "present timing"
           : reports == DisplayReports::kDisplayTiming ? "display timing"
                                                       : "none (pictures paced by present wait or the frame fences)";
}

class PresentReportsCheck {
public:
    static constexpr std::int64_t kFirstReportNs = 1'000'000'000;  // the first timed present's report, at the latest
    static constexpr std::int64_t kSlackNs = 2'000'000;            // a stage time's leeway against its present's moments
    static constexpr unsigned kJudged = 32u;                       // the last reports judged
    static constexpr unsigned kWrongMost = 8u;                     // of them out of their moments: refused
    static constexpr std::int64_t kCalibrationSlackNs = 5'000'000; // two calibrations' clocks apart by more, plus 1%

    void reset() noexcept { *this = PresentReportsCheck{}; }

    // A timed present, as it was queued (the runtime's clock, nanoseconds).
    void presented(std::uint64_t id, std::int64_t queued_ns) noexcept {
        if (first_present_ns_ == 0) {
            first_present_ns_ = queued_ns;
        }
        queued_[id % queued_.size()] = Queued{id, queued_ns};
    }

    // A complete report with a stage time, mapped to the runtime's clock, read at read_ns.
    void reported(std::uint64_t id, std::int64_t shown_ns, std::int64_t read_ns) noexcept {
        ++reports_;
        const Queued& q = queued_[id % queued_.size()];
        if (q.id != id || refused_ != nullptr) {
            return;  // not one of the presents kept, or already refused
        }
        const bool wrong = shown_ns < q.queued_ns - kSlackNs || shown_ns > read_ns + kSlackNs;
        wrong_ = ((wrong_ << 1u) | (wrong ? 1u : 0u));
        unsigned count = 0;
        for (std::uint32_t bits = wrong_; bits != 0u; bits &= bits - 1u) ++count;
        if (count >= kWrongMost) {
            refused_ = "its stage times fall outside their presents' own moments";
        }
    }

    // A calibration of the swap chain's own clock against the runtime's: both read together.
    void calibrated(std::int64_t local_ns, std::int64_t runtime_ns) noexcept {
        if (calibrations_++ != 0u && refused_ == nullptr) {
            const std::int64_t local = local_ns - local_ns_;
            const std::int64_t runtime = runtime_ns - runtime_ns_;
            const std::int64_t apart = local > runtime ? local - runtime : runtime - local;
            if (runtime > 0 && apart > kCalibrationSlackNs + runtime / 100) {
                refused_ = "its clock's calibration does not move with the runtime's clock";
            }
        }
        local_ns_ = local_ns;
        runtime_ns_ = runtime_ns;
    }

    // The clock's turn: no report at all within a second of the first timed present.
    void tick(std::int64_t now_ns) noexcept {
        if (refused_ == nullptr && reports_ == 0u && first_present_ns_ != 0 && now_ns - first_present_ns_ > kFirstReportNs) {
            refused_ = "no report within a second of its first timed present";
        }
    }

    [[nodiscard]] bool refused() const noexcept { return refused_ != nullptr; }
    [[nodiscard]] const char* why() const noexcept { return refused_ != nullptr ? refused_ : ""; }
    [[nodiscard]] std::uint32_t reports() const noexcept { return reports_; }

private:
    struct Queued {
        std::uint64_t id = 0;
        std::int64_t queued_ns = 0;
    };
    std::array<Queued, 64> queued_{};
    std::int64_t first_present_ns_ = 0;
    std::uint32_t reports_ = 0u;
    std::uint32_t wrong_ = 0u;  // the last kJudged reports, one bit each (1: out of its moments)
    std::uint32_t calibrations_ = 0u;
    std::int64_t local_ns_ = 0;
    std::int64_t runtime_ns_ = 0;
    const char* refused_ = nullptr;
};

}  // namespace galaxy::render
