#pragma once

// Switch Pro Controller, Switch 2 Pro Controller, PlayStation (DualShock 4,
// DualSense, DualSense Edge), Steam Controller and generic game controller
// (generic_hid.h) input over Windows HID. One worker thread blocks on an
// overlapped ReadFile per device plus a device-change event
// (CM_Register_Notification on the HID interface class), so it costs nothing
// while idle and wakes at the controller's report rate. The input consumer
// only copies the latest decoded state.

#include "galaxy/controller_roster.h"
#include "galaxy/input_bindings.h"
#include "galaxy/switch_controller.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace galaxy::host {

// The HID worker's pads. The worker waits on four handles whatever the number of pads: each pad's read and write completions
// reach it through the thread pool (controller_hid.cpp IoWait), so the Windows wait limit of 64 handles does not set the count.
// A pad's slot is the u32 of input::DeviceKey and ControllerInfo (the top two values are the phone's screen and the keyboard);
// kMaxHidPads is the size of this worker's tables (published pads, rumble handles), not a limit of the key.
inline constexpr std::size_t kMaxHidPads = 256;

struct HidPadState {
    bool connected = false;
    // A report has been read: until then there is nothing to play with (a raw stick's 0 is its far corner).
    bool reported = false;
    input::ControlScheme scheme = input::ControlScheme::SwitchPro;
    input::switch_hid::DecodedState decoded{};
    // Switch sticks are raw and calibrated here; the other families arrive
    // normalised.
    input::switch_hid::StickCal left{};
    input::switch_hid::StickCal right{};
    // Every button down in a report since the last consuming read (P-075); read_hid_pads adds them to decoded.buttons.
    std::uint32_t pressed = 0;
    // CT7: the triggers (left, right) since the last consuming read: pulled at all (digital triggers) and their deepest
    // pull (normalised pads, 0..1); apply_trigger_latch adds them to decoded.
    std::array<bool, 2> trigger_pulled{};
    std::array<float, 2> trigger_peak{};
    // Motion shake held until this steady-clock microsecond (0: none).
    std::uint64_t shake_until_us = 0;
    // Pointer movement from the gyro since the previous consuming read
    // (pointer units, 2 = picture width; up positive), integrated per IMU
    // sample in world yaw/pitch (switch_controller.h SwitchMotion).
    float gyro_x = 0.0f;
    float gyro_y = 0.0f;
    // The last report carried IMU samples.
    bool imu_live = false;
    // Those samples have no turn rate: tilt and shake without a pointer.
    bool gyro_missing = false;
    // The touch surface (DecodedState::touch_*): the finger's travel since the previous consuming read (the
    // surface's width and height are 1 each; a finger put down moves nothing), whether one is down, and whether the
    // controller reports a surface.
    float touch_dx = 0.0f;
    float touch_dy = 0.0f;
    bool touch_down = false;
    bool touch_live = false;
    unsigned gyro_rest_windows = 0;
    // Controller orientation: the gravity reaction (up) in the SDL frame,
    // low-passed (SwitchMotion), valid once the IMU has streamed.
    std::array<float, 3> gravity{0.0f, 1.0f, 0.0f};
    bool gravity_valid = false;
    // input 1.6 (mods): the last report's motion sample and where the finger is.
    bool imu_sampled = false;
    input::switch_hid::ImuSample imu_sample{};
    float touch_x = 0.0f;
    float touch_y = 0.0f;
    // Worker slot of this controller.
    std::uint32_t slot = 0;
};

// One report into the state the game reads: what is down now, and every press and trigger pull since the last consuming read
// (P-075, CT7: one made and let go between two reads is there for the next; the reader's own threshold sees a trigger's
// deepest pull). A pad that reports 1000 times a second loses none of them to a game that reads 60 times.
inline void keep_hid_report(HidPadState& state, const input::switch_hid::DecodedState& decoded) noexcept {
    state.decoded = decoded;
    state.pressed |= decoded.buttons;
    state.trigger_pulled[0] = state.trigger_pulled[0] || decoded.left_trigger;
    state.trigger_pulled[1] = state.trigger_pulled[1] || decoded.right_trigger;
    if (decoded.normalized) {
        const float left = decoded.axes[static_cast<std::size_t>(input::PadAxis::LeftTrigger)];
        const float right = decoded.axes[static_cast<std::size_t>(input::PadAxis::RightTrigger)];
        state.trigger_peak[0] = state.trigger_peak[0] > left ? state.trigger_peak[0] : left;
        state.trigger_peak[1] = state.trigger_peak[1] > right ? state.trigger_peak[1] : right;
    }
}

// CT7: a pad's latched triggers into its decoded state: a digital trigger pulled since the last read is pulled, a
// normalised trigger reads at least its deepest pull since then (a tap shorter than a step is not lost).
inline void apply_trigger_latch(HidPadState& state) noexcept {
    state.decoded.left_trigger = state.decoded.left_trigger || state.trigger_pulled[0];
    state.decoded.right_trigger = state.decoded.right_trigger || state.trigger_pulled[1];
    if (state.decoded.normalized) {
        float& left = state.decoded.axes[static_cast<std::size_t>(input::PadAxis::LeftTrigger)];
        float& right = state.decoded.axes[static_cast<std::size_t>(input::PadAxis::RightTrigger)];
        left = left > state.trigger_peak[0] ? left : state.trigger_peak[0];
        right = right > state.trigger_peak[1] ? right : state.trigger_peak[1];
    }
}

// Vibration: the game's rumble strength (rumble.h) at the controller in use.
// The game thread publishes the game's state with every
// player's input sample; the controller worker drives the motor (XInput, HID
// output reports) and turns it off when publications stop for
// rumble::kStallUs, the window loses focus, a pause or HOME menu opens, the
// controller disconnects or the process exits. A hidden window (test
// sessions) never drives a motor.
struct RumbleTarget {
    enum class Kind : std::uint8_t { None, XInput, Hid };
    Kind kind = Kind::None;
    std::uint32_t slot = 0;  // XInput user index or HID worker slot
    input::ControlScheme scheme = input::ControlScheme::Xbox;  // Hid: the controller family
    friend bool operator==(RumbleTarget, RumbleTarget) = default;
};
struct RumbleRequest {
    bool motor_on = false;   // the game's strength is above zero
    std::uint8_t level = 0;  // the game's strength, 0..rumble::kLevelSteps
    std::uint8_t strength = 0;  // percent; 0 = vibration off
    RumbleTarget target{};
    bool focused = false;
    bool paused = false;
    // input 1.6 rumble_ex: the two motors apart (both 0: `level` drives them as the game's does) and HD rumble's
    // frequencies (0: the actuator's own).
    std::uint8_t low = 0, high = 0;
    float low_hz = 0.0f, high_hz = 0.0f;
};
// Players 3 and 4 (input.seats), as player 1's and the co-star's; `player` 2 or 3.
void publish_seat_rumble_request(std::uint32_t player, const RumbleRequest& request) noexcept;
void publish_rumble_request(const RumbleRequest& request) noexcept;
// Every motor off (exit, crash handler); idempotent, bounded waits.
void stop_all_rumble() noexcept;
[[nodiscard]] bool rumble_output_disabled() noexcept;

// Starts the worker on first use; later calls are free.
void ensure_controller_hid_started() noexcept;
// How the pads are read.
enum class HidRead : std::uint8_t {
    Take,     // with every press, trigger pull and movement since the last taking read, which start again
    Restart,  // the first one after a time not read (another window was in front): what was kept meanwhile is dropped
    Look,     // as they are in their last reports; nothing is taken
};
// One pad read so: the state to play with; `kept` starts again where `how` takes.
[[nodiscard]] inline HidPadState read_hid_pad(HidPadState& kept, HidRead how) noexcept {
    const auto clear = [&kept] {
        kept.pressed = 0u;
        kept.trigger_pulled = {};
        kept.trigger_peak = {};
        kept.gyro_x = 0.0f;
        kept.gyro_y = 0.0f;
        kept.touch_dx = 0.0f;
        kept.touch_dy = 0.0f;
    };
    if (how == HidRead::Restart) clear();
    HidPadState read = kept;
    if (how == HidRead::Take) {
        // A press that came and went between two reads is down for this one (P-075); a trigger pulled meanwhile too (CT7).
        read.decoded.buttons |= kept.pressed;
        apply_trigger_latch(read);
        clear();
    }
    return read;
}
// Replaces `out` with every pad that has sent a report. Returns the number written. Never blocks on device I/O.
std::size_t read_hid_pads(std::vector<HidPadState>& out, HidRead how) noexcept;
// Steady-clock microseconds, the time base of shake_until_us.
[[nodiscard]] std::uint64_t controller_hid_now_us() noexcept;

// The HID controllers attached now, by model name (settings UI, button icons). With the worker running these are its
// devices and slots; without it, the presence thread's list (made at its start and at each device change), numbered in
// order. Never enumerates or opens a device on the caller's thread.
// The battery of the controller in an XInput slot, as the presence thread last read it.
[[nodiscard]] input::PadBattery xinput_battery(std::uint32_t slot) noexcept;
std::size_t hid_controllers(std::span<input::ControllerInfo> out) noexcept;

// XInput user slots with a controller (bit per slot), as the presence thread last found them: it asks every slot every
// kXInputProbeMs (a call on an empty slot is slow; Microsoft's guidance is to ask empty slots every few seconds, never on
// a frame's path). The first call starts it. A reader that finds a slot gone says so (xinput_slot_lost) and stops
// reading it until the thread sees it again.
inline constexpr unsigned kXInputProbeMs = 2000u;
[[nodiscard]] std::uint32_t xinput_present_mask() noexcept;
void xinput_slot_lost(std::uint32_t slot) noexcept;

// Joy-Con halves: those connected, whether a left half's L or a right half's R is held, and the pairs (each pair is
// one controller; a half without its partner is none). `paired` grows with every pair made. While the Pair Joy-Con
// screen is open (set_joycon_pairing), a left and a right whose L and R are held together pair, leaving the partners
// they had; otherwise the only unpaired left and the only unpaired right pair by themselves.
struct JoyConStatus {
    std::uint8_t lefts = 0;
    std::uint8_t rights = 0;
    bool left_held = false;
    bool right_held = false;
    std::uint8_t pairs = 0;
    std::uint32_t paired = 0;
    std::uint8_t left_presses = 0;  // button presses on the left halves, counted round (while the screen shows)
    std::uint8_t right_presses = 0;
    friend bool operator==(const JoyConStatus&, const JoyConStatus&) = default;
};
[[nodiscard]] JoyConStatus joycon_status() noexcept;
void set_joycon_pairing(bool on) noexcept;

// The HID interfaces present of `vendor`'s `products`, by device path (a real Wii Remote's, wiimote_hid.cpp).
[[nodiscard]] std::vector<std::wstring> hid_interface_paths(std::uint16_t vendor,
                                                           std::span<const std::uint16_t> products);
// A hidden start (launch_args.h started_hidden, a test): it drives no motor and takes no Wii Remote.
[[nodiscard]] bool hidden_test_session() noexcept;

#if defined(_WIN32)
namespace detail {
// Tests: before the worker starts, the one controller it is to have: `reader` (a HANDLE opened for overlapped reads and writes,
// taken over) gives a DualSense's USB reports. No controller of the computer's is listed, opened or written to.
void set_only_hid_pad_for_tests(void* reader) noexcept;
}  // namespace detail
#endif

}  // namespace galaxy::host
