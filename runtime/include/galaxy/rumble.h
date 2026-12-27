#pragma once

// Controller vibration: the game plays its rumble patterns itself and hands
// each player's strength, 0 off to 255 (input_control NEBULA_INPUT_RUMBLE);
// the motor model below takes it to the controller in use at that device's own
// resolution, with no patterns of the host's own.
//
// Encodings: Switch Pro Controller HD rumble per dekuNukem
// Nintendo_Switch_Reverse_Engineering (rumble_data_table.md); Pro Controller 2
// packet layout per SDL's zlib-licensed SDL_hidapi_switch2.c. Independent
// implementations.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace galaxy::input::rumble {

// tune.<scheme>.vibration turns the motor on or off; tune.<scheme>.rumble is
// its strength in percent, 10..100 in steps of 10.
inline constexpr std::uint8_t kMinStrength = 10;
inline constexpr std::uint8_t kMaxStrength = 100;
inline constexpr std::uint8_t kStrengthStep = 10;
inline constexpr std::uint8_t kDefaultStrength = 50;
// The nearest step (ties go down) within 10..100; not a number: the default.
[[nodiscard]] inline std::uint8_t snap_strength(float percent) noexcept {
    if (!std::isfinite(percent)) return kDefaultStrength;
    const float steps = (std::clamp<float>(percent, kMinStrength, kMaxStrength) - kMinStrength) / kStrengthStep;
    int whole = static_cast<int>(std::floor(steps));
    if (steps - static_cast<float>(whole) > 0.5f) ++whole;
    return static_cast<std::uint8_t>(kMinStrength + kStrengthStep * whole);
}

// Published levels keep the game's 255 steps: every motor driven here has as
// many or more (XInput 16 bits, the Switch 2's 10-bit amplitude, the Switch HD
// amplitude's 100 codes, the PlayStation motors' 8 bits); a motor only on or
// off (the GameCube pad, a real Wii Remote) pulses for the level.
inline constexpr std::uint8_t kLevelSteps = 255;
[[nodiscard]] std::uint8_t quantize_level(float level) noexcept;

// Output strength for a quantized level (0..kLevelSteps) at `strength`
// percent: Switch HD rumble amplitude of the 160 Hz low band (the 320 Hz high
// band, the audible part, runs at kSwitchHighShare of it) and the XInput
// light motor (the heavy motor stays off). The lowest strength still reaches
// the actuators' threshold.
inline constexpr float kSwitchLowAmplitudeMin = 0.18f;
inline constexpr float kSwitchLowAmplitudeMax = 0.70f;
inline constexpr float kSwitchHighShare = 0.35f;
inline constexpr float kXInputSpeedMin = 0.15f;
[[nodiscard]] float switch_low_amplitude(std::uint8_t level, std::uint8_t strength) noexcept;

// Switch Pro Controller: one actuator's 4 bytes, high band (frequency +
// amplitude) then low band. Frequency in Hz (40.875-1252), amplitude 0..1
// (values above 1 clamp to 1).
[[nodiscard]] std::array<std::uint8_t, 4> encode_switch_hd_rumble(
    float high_hz, float high_amplitude, float low_hz, float low_amplitude) noexcept;
// 00 01 40 40: 320 Hz / 160 Hz at zero amplitude.
inline constexpr std::array<std::uint8_t, 4> kSwitchNeutralRumble{0x00, 0x01, 0x40, 0x40};
inline constexpr float kSwitchMotorLowHz = 160.0f;
inline constexpr float kSwitchMotorHighHz = 320.0f;
// Both actuators; level 0 or strength 0 is the neutral frame.
[[nodiscard]] std::array<std::uint8_t, 8> switch_pro_motor_rumble(std::uint8_t level, std::uint8_t strength) noexcept;
// Output report 0x10 (rumble only): id, packet number, left 4, right 4.
// Returns the meaningful length (pad the rest of `out` with zeros).
std::size_t build_switch_pro_rumble_report(std::uint8_t packet_number,
                                           const std::array<std::uint8_t, 8>& rumble,
                                           std::span<std::uint8_t> out) noexcept;

// Switch 2 Pro Controller: USB HID output report 0x02, 64 bytes.
inline constexpr std::uint8_t kSwitch2RumbleReport = 0x02;
inline constexpr std::size_t kSwitch2RumbleReportBytes = 64;
inline constexpr std::uint16_t kSwitch2HighFrequency = 0x187;
inline constexpr std::uint16_t kSwitch2LowFrequency = 0x112;
// Amplitudes above this are not sent (SDL's limit for the actuators).
inline constexpr std::uint16_t kSwitch2MaxAmplitude = 29000;
// 5 bytes: 10-bit frequencies and amplitudes packed as SDL_hidapi_switch2.c.
[[nodiscard]] std::array<std::uint8_t, 5> encode_switch2_hd_rumble(
    std::uint16_t high_frequency, std::uint16_t high_amplitude,
    std::uint16_t low_frequency, std::uint16_t low_amplitude) noexcept;
// Report 0x02: sequence nibble 0x5n at 1 and 0x11, the motor at 2..6 and
// 0x12..0x16, amplitudes as switch_pro_motor_rumble scaled to the limit.
std::size_t build_switch2_rumble_report(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength,
                                        std::span<std::uint8_t> out) noexcept;
// A Joy-Con 2 half: report 0x01, one motor.
std::size_t build_joycon2_rumble_report(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength,
                                        std::span<std::uint8_t> out) noexcept;
// The GameCube pad: report 0x03, a motor only on or off, pulsed for its strength by `error` (kept between calls).
std::size_t build_gamecube_rumble_report(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength,
                                         std::uint16_t& error, std::span<std::uint8_t> out) noexcept;

struct XInputMotors {
    std::uint16_t left = 0;   // low-frequency (heavy) motor
    std::uint16_t right = 0;  // high-frequency (light) motor
};
[[nodiscard]] XInputMotors xinput_motor_speeds(std::uint8_t level, std::uint8_t strength) noexcept;
// input 1.6 rumble_ex: each motor at its own 0..kLevelSteps, at `strength` percent; both 0 is xinput_motor_speeds(level).
[[nodiscard]] XInputMotors split_motor_speeds(std::uint8_t level, std::uint8_t low, std::uint8_t high,
                                              std::uint8_t strength) noexcept;
// Both Switch actuators with the low band at `low` and the high band at `high`, at the frequencies given (0: 160, 320 Hz).
[[nodiscard]] std::array<std::uint8_t, 8> switch_pro_split_rumble(std::uint8_t low, std::uint8_t high, float low_hz,
                                                                  float high_hz, std::uint8_t strength) noexcept;

// The physical motor runs only while the motor level is above zero, the game has published
// its state within kStallUs (a stalled game never leaves a motor running), the game window
// has focus, no pause or HOME menu is open and vibration is on (strength not zero). A closed
// gate stops the motor at once.
inline constexpr std::uint64_t kStallUs = 100'000;
struct GateInputs {
    bool game_motor_on = false;
    std::uint64_t now_us = 0;
    std::uint64_t published_us = 0;  // last publication of the game's state
    bool focused = false;
    bool paused = false;
    std::uint8_t strength = 0;
};
[[nodiscard]] bool motor_should_run(const GateInputs& inputs) noexcept;

// What the window's thread sends the players' motors, of a host that sends a level by a controller's number (SDL, Apple):
// the game's thread publishes each player's (the co-star's second, input.seats' after it), and the same gate lets it
// through.
class MotorLevels {
public:
    static constexpr std::size_t kPlayers = 4u;
    struct Level {
        std::uint32_t pad = 0u;   // the controller's number, 0 for none
        std::uint32_t low = 0u;   // the slow heavy motor, 0 to 65535
        std::uint32_t high = 0u;  // the fast light one
        friend bool operator==(const Level&, const Level&) = default;
    };

    // True when it differs from the last one: the window's thread is woken for it.
    bool publish(std::size_t player, std::uint32_t pad, float low, float high, std::uint64_t now_us) noexcept;
    // `in_front`: the game is in sight and has the focus.
    [[nodiscard]] Level now(std::size_t player, bool in_front, std::uint64_t now_us) const noexcept;

private:
    struct Player {
        std::atomic<std::uint64_t> value{0u};  // the pad above the two levels
        std::atomic<std::uint64_t> published_us{0u};
    };
    std::array<Player, kPlayers> players_{};
};

}  // namespace galaxy::input::rumble
