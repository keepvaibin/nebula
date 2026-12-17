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

// The three ways to read a pad.
void test_reads() {
    using galaxy::host::HidRead;
    namespace pad = galaxy::input::pad;
    galaxy::host::HidPadState kept;
    kept.pressed = pad::bit(pad::kSouthBit);
    kept.trigger_pulled = {true, false};
    kept.gyro_x = 0.5f;
    const galaxy::host::HidPadState looked = galaxy::host::read_hid_pad(kept, HidRead::Look);
    expect(looked.decoded.buttons == 0u && !looked.decoded.left_trigger, "a look gives what is down now, not what was");
    expect(kept.pressed != 0u && kept.gyro_x == 0.5f, "a look takes nothing");
    galaxy::host::HidPadState played = kept;
    const galaxy::host::HidPadState taken = galaxy::host::read_hid_pad(played, HidRead::Take);
    expect(taken.decoded.buttons == pad::bit(pad::kSouthBit) && taken.decoded.left_trigger && taken.gyro_x == 0.5f,
           "P-075: a press between two reads is down for the next");
    expect(galaxy::host::read_hid_pad(played, HidRead::Take).decoded.buttons == 0u, "and once only");
    kept.decoded.buttons = pad::bit(pad::kEastBit);  // still held as the window comes back
    const galaxy::host::HidPadState back = galaxy::host::read_hid_pad(kept, HidRead::Restart);
    expect(back.decoded.buttons == pad::bit(pad::kEastBit) && !back.decoded.left_trigger && back.gyro_x == 0.0f,
           "a press made for another window is nobody's; one still held is held");
    expect(kept.pressed == 0u, "and it does not come later");
}

}  // namespace

int main() {
    test_trigger_latch();
    test_reads();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "controller hid tests passed\n";
    return 0;
}
