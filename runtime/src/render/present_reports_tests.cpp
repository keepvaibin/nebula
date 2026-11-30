// G10.14c: which display reports pace a swap chain, and present timing's reports judged (present_reports.h), with fake
// swap chains: present timing that never reports, that reports soundly, whose clock's calibration does not move, and a
// device with neither.
#include "galaxy/render/present_reports.h"

#include <cstdint>
#include <cstdio>

using galaxy::render::DisplayReports;
using galaxy::render::PresentReportsCheck;
using galaxy::render::choose_display_reports;

namespace {

bool expect(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what);
    return ok;
}

constexpr std::int64_t kMs = 1'000'000;
constexpr std::int64_t kFrame = 16'666'667;

// A fake present timing swap chain at 60 Hz: present i queued at i frames, shown `latency` later, read a frame after
// that; its own clock calibrated each second at `local_rate` of the runtime's (0: a clock that does not move).
struct FakeSwapchain {
    std::int64_t latency = 30 * kMs;
    bool reports = true;
    double local_rate = 1.0;
    bool stuck_mapping = false;  // every stage time in a second maps to the second's start (the phone of A-013)

    void run(PresentReportsCheck& check, int frames) const {
        const std::int64_t start = 5'000 * kMs;
        for (int i = 0; i < frames; ++i) {
            const std::int64_t queued = start + i * kFrame;
            if (i % 60 == 0) {
                check.calibrated(static_cast<std::int64_t>(1'000'000 + local_rate * static_cast<double>(queued - start)), queued);
            }
            check.presented(static_cast<std::uint64_t>(i + 1), queued);
            const std::int64_t read = queued + kFrame;
            if (reports && i >= 2) {
                const std::int64_t q = queued - 2 * kFrame;
                const std::int64_t second = start + ((q - start) / (60 * kFrame)) * 60 * kFrame;
                const std::int64_t shown = stuck_mapping ? second + 1'017 * kMs : q + latency;
                check.reported(static_cast<std::uint64_t>(i - 1), shown, read);
            }
            check.tick(read);
        }
    }
};

}  // namespace

int main() {
    bool ok = true;

    // The choice, by what the device has.
    ok &= expect(choose_display_reports(true, true, false) == DisplayReports::kPresentTiming, "present timing first");
    ok &= expect(choose_display_reports(true, true, true) == DisplayReports::kDisplayTiming,
                 "present timing refused: display timing takes over");
    ok &= expect(choose_display_reports(true, false, true) == DisplayReports::kNone,
                 "present timing refused, no display timing: none");
    ok &= expect(choose_display_reports(false, true, false) == DisplayReports::kDisplayTiming, "display timing alone");
    ok &= expect(choose_display_reports(false, false, false) == DisplayReports::kNone, "neither: none");

    // Present timing with sound reports is kept.
    {
        PresentReportsCheck check;
        FakeSwapchain{}.run(check, 600);
        ok &= expect(!check.refused() && check.reports() > 500u, "sound reports are used");
    }
    // A late but sound report (a picture shown 3 refreshes after its present) is kept.
    {
        PresentReportsCheck check;
        FakeSwapchain fake;
        fake.latency = 3 * kFrame - kMs;
        fake.run(check, 600);
        ok &= expect(!check.refused(), "late reports within their moments are used");
    }
    // Present timing that never reports falls back after a second.
    {
        PresentReportsCheck check;
        FakeSwapchain fake;
        fake.reports = false;
        fake.run(check, 59);
        ok &= expect(!check.refused(), "under a second without reports is not refused yet");
        fake.run(check, 120);
        ok &= expect(check.refused(), "no report within a second falls back");
    }
    // Reports that map every present of a second to one moment (A-013's phone) fall back.
    {
        PresentReportsCheck check;
        FakeSwapchain fake;
        fake.stuck_mapping = true;
        fake.run(check, 60);
        ok &= expect(check.refused(), "stage times outside their presents' moments fall back");
    }
    // A calibration whose swap chain clock does not move falls back at the second calibration.
    {
        PresentReportsCheck check;
        check.calibrated(1'000'000, 5'000 * kMs);
        check.calibrated(1'000'000, 6'000 * kMs);
        ok &= expect(check.refused(), "a calibration that does not move falls back");
        PresentReportsCheck steady;
        steady.calibrated(1'000'000, 5'000 * kMs);
        steady.calibrated(1'000'000 + 1'000 * kMs + 200'000, 6'000 * kMs);
        ok &= expect(!steady.refused(), "a calibration that moves with the runtime's clock is kept");
    }
    // Neither extension: no check runs, nothing is refused, the choice says none.
    {
        PresentReportsCheck check;
        check.tick(10'000 * kMs);
        ok &= expect(!check.refused(), "no timed present: nothing to refuse");
    }

    std::printf(ok ? "present reports: all passed\n" : "present reports: FAILED\n");
    return ok ? 0 : 1;
}
