// The HID pads' trigger latch (controller_hid.h, CT7).

#include "galaxy/controller_hid.h"

#include <cstddef>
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

// CT7: a trigger pulled and let go between two reads of a pad is pulled for the next read: the digital triggers' bits
// and a normalised trigger's deepest pull are latched, and a read that consumes them starts afresh.
void test_trigger_latch() {
    galaxy::host::HidPadState state;
    state.decoded.left_trigger = false;
    state.trigger_pulled = {true, false};
    galaxy::host::HidPadState read = state;
    galaxy::host::apply_trigger_latch(read);
    expect(read.decoded.left_trigger && !read.decoded.right_trigger, "CT7: a digital trigger tapped between reads is pulled");
    galaxy::host::HidPadState normal;
    normal.decoded.normalized = true;
    normal.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::RightTrigger)] = 0.0f;  // let go by the read
    normal.trigger_peak = {0.1f, 0.8f};
    galaxy::host::apply_trigger_latch(normal);
    expect(normal.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::RightTrigger)] == 0.8f &&
               normal.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::LeftTrigger)] == 0.1f,
           "CT7: a normalised trigger reads its deepest pull since the last read");
    galaxy::host::HidPadState held;
    held.decoded.normalized = true;
    held.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::LeftTrigger)] = 0.9f;
    held.trigger_peak = {0.5f, 0.0f};
    galaxy::host::apply_trigger_latch(held);
    expect(held.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::LeftTrigger)] == 0.9f,
           "CT7: a trigger held deeper than its latch reads as held");
}

}  // namespace

int main() {
    test_trigger_latch();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "controller hid tests passed\n";
    return 0;
}
