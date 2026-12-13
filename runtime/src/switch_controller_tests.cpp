// The Switch 2 controller's motion timing (switch_controller.h, CT2).

#include "galaxy/switch_controller.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << "\n";
        ++g_failures;
    }
}

using Bytes = std::vector<std::uint8_t>;

// CT2: the Switch 2's gyro is timed by its own clock. Once its timestamps are found to be microseconds, each sample's
// imu_dt is the time since the last by those timestamps: 4 ms apart they read 4 ms however the reports arrive (a burst
// over Bluetooth LE), a lost report reads 8 ms, a wrap of the 32-bit clock reads right, and a gap past a quarter second
// reads 0 (the host's clock then applies).
void test_switch2_imu_clock() {
    namespace sw = galaxy::input::switch_hid;
    const auto report = [](std::uint32_t timestamp) {
        Bytes r(64, 0);
        r[0] = 0x05;
        r[0x2b] = static_cast<std::uint8_t>(timestamp);
        r[0x2c] = static_cast<std::uint8_t>(timestamp >> 8);
        r[0x2d] = static_cast<std::uint8_t>(timestamp >> 16);
        r[0x2e] = static_cast<std::uint8_t>(timestamp >> 24);
        r[0x37] = 0x10;  // a turn on the first gyro axis
        return r;
    };
    for (const std::uint32_t start : {1000u, 0xFFFFFFFFu - 4000u * 110u}) {
        sw::Switch2ImuState imu;
        std::uint32_t timestamp = start;
        sw::DecodedState state;
        int decoded = 0;
        while (!imu.ready && decoded < 200) {
            state = {};
            (void)sw::decode_switch2_report(report(timestamp), imu, state);
            timestamp += 4000u;
            ++decoded;
        }
        expect(imu.ready && imu.gyro_full_scale == 34.8f && imu.seconds_per_tick == 1e-6f,
               "Switch 2: microsecond timestamps found");
        bool steady = true;
        for (int i = 0; i < 40; ++i) {  // past the wrap for the second start
            state = {};
            steady = steady && sw::decode_switch2_report(report(timestamp), imu, state) && state.imu_count == 1u &&
                     std::fabs(state.imu_dt - 0.004f) < 1e-6f;
            timestamp += 4000u;
        }
        expect(steady, "CT2: Switch 2 samples 4 ms apart by its clock read 4 ms (across a wrap too)");
        timestamp += 4000u;  // one report lost
        state = {};
        (void)sw::decode_switch2_report(report(timestamp), imu, state);
        expect(std::fabs(state.imu_dt - 0.008f) < 1e-6f, "CT2: a lost report reads 8 ms");
        timestamp += 400000u;  // 0.4 s of nothing
        state = {};
        (void)sw::decode_switch2_report(report(timestamp), imu, state);
        expect(state.imu_dt == 0.0f, "CT2: a gap past a quarter second reads 0 (the host's clock applies)");
    }
}

}  // namespace

int main() {
    test_switch2_imu_clock();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "switch controller tests passed\n";
    return 0;
}
