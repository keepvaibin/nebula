// The real Wii Remote's motor as the host drives it (wiimote_hid.h, CT1): when it may run, and the reports it is sent.

#include "galaxy/wiimote_hid.h"

#include <cstdint>
#include <iostream>
#include <span>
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

// CT1: the real Wii Remote's motor. It runs only while the motor bit is on, fresh (set within 100 ms), the remote is the
// input in use, the window has focus, no menu is open and the process is not stopping; a change is sent at once as a
// rumble report. Planted: switching away mid-pulse sends the remote its rumble-off (the motor buzzed on before).
void test_remote_motor() {
    namespace wm = galaxy::input::wiimote;
    wm::MotorGate gate;
    gate.asked = true;
    gate.asked_us = 1'000'000;
    gate.now_us = 1'050'000;
    gate.active = true;
    expect(wm::motor_wanted(gate), "CT1: motor bit on, fresh, in use, focused: runs");
    wm::MotorGate stalled = gate;
    stalled.now_us = 1'200'000;
    expect(!wm::motor_wanted(stalled), "CT1: no motor bit for over 100 ms (a stalled game): off");
    wm::MotorGate away = gate;
    away.active = false;
    expect(!wm::motor_wanted(away), "CT1: switched away from the remote: off");
    wm::MotorGate unfocused = gate;
    unfocused.focused = false;
    expect(!wm::motor_wanted(unfocused), "CT1: window without focus: off");
    wm::MotorGate paused = gate;
    paused.paused = true;
    expect(!wm::motor_wanted(paused), "CT1: pause or HOME menu: off");
    wm::MotorGate stopping = gate;
    stopping.stopping = true;
    expect(!wm::motor_wanted(stopping), "CT1: exit or crash: off");
    wm::MotorGate future = gate;
    future.asked_us = 2'000'000;
    expect(!wm::motor_wanted(future), "CT1: a motor bit from the future is not trusted");

    std::vector<Bytes> sent;
    const auto send = [&sent](std::span<const std::uint8_t> report) {
        sent.emplace_back(report.begin(), report.end());
        return true;
    };
    wm::RemoteMotor motor;
    expect(motor.apply(wm::motor_wanted(gate), send) && motor.on() && sent.size() == 1u && sent[0].size() >= 2u &&
               sent[0][0] == 0x10u && (sent[0][1] & 1u) == 1u,
           "CT1: the motor's start is sent at once (report 0x10, rumble bit on)");
    expect(!motor.apply(wm::motor_wanted(gate), send) && sent.size() == 1u, "CT1: no report while nothing changes");
    // The planted case: the player switches to a pad mid-pulse.
    expect(motor.apply(wm::motor_wanted(away), send) && !motor.on() && sent.size() == 2u && sent[1][0] == 0x10u &&
               (sent[1][1] & 1u) == 0u,
           "CT1: switching away mid-pulse emits the rumble-off");
    (void)motor.apply(true, send);
    expect(motor.release(send) && !motor.on() && sent.back()[0] == 0x10u && (sent.back()[1] & 1u) == 0u,
           "CT1: the worker letting the remote go sends its rumble-off");
    bool refuse = true;
    const auto failing = [&refuse](std::span<const std::uint8_t>) { return !refuse; };
    (void)motor.apply(true, send);
    expect(!motor.apply(false, failing) && motor.on(), "CT1: a rumble-off that did not go is still owed");
    refuse = false;
    expect(motor.apply(false, failing) && !motor.on(), "CT1: and is sent at the next call");
}

}  // namespace

int main() {
    test_remote_motor();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "wiimote hid tests passed\n";
    return 0;
}
