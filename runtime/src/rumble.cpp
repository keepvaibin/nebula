#include "galaxy/rumble.h"

#include <algorithm>
#include <cmath>

namespace galaxy::input::rumble {

namespace {

int encoded_frequency(float hz) noexcept {
    const float clamped = std::clamp(std::isfinite(hz) ? hz : 160.0f, 40.875f, 1252.0f);
    return static_cast<int>(std::lround(std::log2(clamped / 10.0f) * 32.0f));
}

// 0..100 (0 = silent); amplitudes at or under 0.12 have no documented code
// and are sent as silent.
int encoded_amplitude(float amplitude) noexcept {
    const float a = std::clamp(std::isfinite(amplitude) ? amplitude : 0.0f, 0.0f, 1.0f);
    if (a > 0.23f) return std::clamp(static_cast<int>(std::lround(std::log2(a * 8.7f) * 32.0f)), 0, 100);
    if (a > 0.12f) return std::clamp(static_cast<int>(std::lround(std::log2(a * 17.0f) * 16.0f)), 0, 100);
    return 0;
}

float strength_fraction(std::uint8_t strength) noexcept {
    const float s = std::clamp<float>(strength, kMinStrength, kMaxStrength);
    return (s - kMinStrength) / static_cast<float>(kMaxStrength - kMinStrength);
}

float level_fraction(std::uint8_t level) noexcept {
    return static_cast<float>(std::min(level, kLevelSteps)) / static_cast<float>(kLevelSteps);
}

// A2.2: the heavy (low-frequency) motor's share of a level at full strength. The Wii Remote's one motor is a light buzz,
// which the light motor carries alone at the least strength; the stronger the player sets the rumble, the more of the
// heavy motor's body joins it, up to half its speed (more drowns the buzz the game's rumble patterns are written for).
constexpr float kXInputHeavyMax = 0.5f;

}  // namespace

std::uint8_t quantize_level(float level) noexcept {
    if (!std::isfinite(level) || level <= 0.0f) return 0;
    return static_cast<std::uint8_t>(std::clamp<long>(std::lround(level * kLevelSteps), 1, kLevelSteps));
}

float switch_low_amplitude(std::uint8_t level, std::uint8_t strength) noexcept {
    if (level == 0u || strength == 0u) return 0.0f;
    return level_fraction(level) *
           (kSwitchLowAmplitudeMin + (kSwitchLowAmplitudeMax - kSwitchLowAmplitudeMin) * strength_fraction(strength));
}

std::array<std::uint8_t, 4> encode_switch_hd_rumble(float high_hz, float high_amplitude, float low_hz,
                                                    float low_amplitude) noexcept {
    const int high = std::clamp((encoded_frequency(std::max(high_hz, 81.75f)) - 0x60) * 4, 0, 0x1FC);
    const int low = std::clamp(encoded_frequency(std::min(low_hz, 626.0f)) - 0x40, 0, 0x7F);
    const int high_amp = encoded_amplitude(high_amplitude) * 2;
    const int low_code = encoded_amplitude(low_amplitude);
    const int low_amp = ((low_code & 1) != 0 ? 0x8000 : 0) | (low_code / 2 + 64);
    return {static_cast<std::uint8_t>(high & 0xFF),
            static_cast<std::uint8_t>(high_amp + ((high >> 8) & 0xFF)),
            static_cast<std::uint8_t>(low + ((low_amp >> 8) & 0xFF)),
            static_cast<std::uint8_t>(low_amp & 0xFF)};
}

std::array<std::uint8_t, 8> switch_pro_motor_rumble(std::uint8_t level, std::uint8_t strength) noexcept {
    std::array<std::uint8_t, 8> out{};
    const float low = switch_low_amplitude(level, strength);
    const std::array<std::uint8_t, 4> side = low > 0.0f
        ? encode_switch_hd_rumble(kSwitchMotorHighHz, low * kSwitchHighShare, kSwitchMotorLowHz, low)
        : kSwitchNeutralRumble;
    std::copy(side.begin(), side.end(), out.begin());
    std::copy(side.begin(), side.end(), out.begin() + 4);
    return out;
}

std::size_t build_switch_pro_rumble_report(std::uint8_t packet_number, const std::array<std::uint8_t, 8>& rumble,
                                           std::span<std::uint8_t> out) noexcept {
    if (out.size() < 10u) return 0;
    std::fill(out.begin(), out.end(), std::uint8_t{0});
    out[0] = 0x10;
    out[1] = static_cast<std::uint8_t>(packet_number & 0x0Fu);
    std::copy(rumble.begin(), rumble.end(), out.begin() + 2);
    return 10;
}

std::array<std::uint8_t, 5> encode_switch2_hd_rumble(std::uint16_t high_frequency, std::uint16_t high_amplitude,
                                                     std::uint16_t low_frequency, std::uint16_t low_amplitude) noexcept {
    return {static_cast<std::uint8_t>(high_frequency & 0xFFu),
            static_cast<std::uint8_t>(((high_amplitude >> 4) & 0xFCu) | ((high_frequency >> 8) & 0x03u)),
            static_cast<std::uint8_t>((high_amplitude >> 12) | (low_frequency << 4)),
            static_cast<std::uint8_t>((low_amplitude & 0xC0u) | ((low_frequency >> 4) & 0x3Fu)),
            static_cast<std::uint8_t>(low_amplitude >> 8)};
}

std::size_t build_switch2_rumble_report(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength,
                                        std::span<std::uint8_t> out) noexcept {
    if (out.size() < kSwitch2RumbleReportBytes) return 0;
    std::fill(out.begin(), out.end(), std::uint8_t{0});
    const float low_fraction = switch_low_amplitude(level, strength);
    const auto low = static_cast<std::uint16_t>(std::lround(kSwitch2MaxAmplitude * low_fraction));
    const auto high = static_cast<std::uint16_t>(std::lround(kSwitch2MaxAmplitude * low_fraction * kSwitchHighShare));
    out[0] = kSwitch2RumbleReport;
    out[1] = static_cast<std::uint8_t>(0x50u | (sequence & 0x0Fu));
    const auto motor = encode_switch2_hd_rumble(kSwitch2HighFrequency, high, kSwitch2LowFrequency, low);
    std::copy(motor.begin(), motor.end(), out.begin() + 2);
    std::copy(out.begin() + 1, out.begin() + 7, out.begin() + 0x11);
    return kSwitch2RumbleReportBytes;
}

std::size_t build_joycon2_rumble_report(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength,
                                        std::span<std::uint8_t> out) noexcept {
    const std::size_t built = build_switch2_rumble_report(sequence, level, strength, out);
    if (built == 0u) return 0;
    out[0] = 0x01;
    std::fill(out.begin() + 0x11, out.begin() + 0x17, std::uint8_t{0});
    return built;
}

std::size_t build_gamecube_rumble_report(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength,
                                         std::uint16_t& error, std::span<std::uint8_t> out) noexcept {
    if (out.size() < kSwitch2RumbleReportBytes) return 0;
    std::fill(out.begin(), out.end(), std::uint8_t{0});
    out[0] = 0x03;
    out[1] = static_cast<std::uint8_t>(0x50u | (sequence & 0x0Fu));
    if (level == 0u || strength == 0u) {
        error = 0u;
        out[2] = 2u;
        return kSwitch2RumbleReportBytes;
    }
    error = static_cast<std::uint16_t>(error + std::lround(256.0f * switch_low_amplitude(level, strength)));
    if (error >= 256u) {
        error = static_cast<std::uint16_t>(error - 256u);
        out[2] = 1u;
    }
    return kSwitch2RumbleReportBytes;
}

XInputMotors xinput_motor_speeds(std::uint8_t level, std::uint8_t strength) noexcept {
    if (level == 0u || strength == 0u) return {};
    const float speed = level_fraction(level) * (kXInputSpeedMin + (1.0f - kXInputSpeedMin) * strength_fraction(strength));
    const float heavy = level_fraction(level) * kXInputHeavyMax * strength_fraction(strength);
    return {static_cast<std::uint16_t>(std::lround(65535.0f * std::clamp(heavy, 0.0f, 1.0f))),
            static_cast<std::uint16_t>(std::lround(65535.0f * std::clamp(speed, 0.0f, 1.0f)))};
}

bool motor_should_run(const GateInputs& in) noexcept {
    return in.game_motor_on && in.strength != 0u && in.focused && !in.paused &&
           in.now_us >= in.published_us && in.now_us - in.published_us <= kStallUs;
}

bool MotorLevels::publish(std::size_t player, std::uint32_t pad, float low, float high, std::uint64_t now_us) noexcept {
    const auto level = [](float strength) { return static_cast<std::uint32_t>(std::clamp(strength, 0.0f, 1.0f) * 65535.0f); };
    const std::uint64_t value = (static_cast<std::uint64_t>(pad) << 32u) | (level(low) << 16u) | level(high);
    players_[player].published_us.store(now_us, std::memory_order_relaxed);
    return players_[player].value.exchange(value, std::memory_order_release) != value;
}

MotorLevels::Level MotorLevels::now(std::size_t player, bool in_front, std::uint64_t now_us) const noexcept {
    const std::uint64_t value = players_[player].value.load(std::memory_order_acquire);
    const auto levels = static_cast<std::uint32_t>(value);
    const std::uint64_t published = players_[player].published_us.load(std::memory_order_relaxed);
    // Published after `now_us` was read is fresh.
    const bool run = motor_should_run({levels != 0u, std::max(now_us, published), published, in_front, false, kMaxStrength});
    return {static_cast<std::uint32_t>(value >> 32u), run ? levels >> 16u : 0u, run ? levels & 0xFFFFu : 0u};
}

XInputMotors split_motor_speeds(std::uint8_t level, std::uint8_t low, std::uint8_t high, std::uint8_t strength) noexcept {
    if (low == 0u && high == 0u) return xinput_motor_speeds(level, strength);
    const auto speed = [strength](std::uint8_t motor) {
        const std::uint32_t percent = strength > 100u ? 100u : strength;
        return static_cast<std::uint16_t>(static_cast<std::uint32_t>(motor) * 257u * percent / 100u);
    };
    return {speed(low), speed(high)};
}

std::array<std::uint8_t, 8> switch_pro_split_rumble(std::uint8_t low, std::uint8_t high, float low_hz, float high_hz,
                                                    std::uint8_t strength) noexcept {
    const auto amplitude = [strength](std::uint8_t motor) {
        const float percent = static_cast<float>(strength > 100u ? 100u : strength) / 100.0f;
        return static_cast<float>(motor) / static_cast<float>(kLevelSteps) * percent * kSwitchLowAmplitudeMax;
    };
    const std::array<std::uint8_t, 4> side =
        (low == 0u && high == 0u) || strength == 0u
            ? kSwitchNeutralRumble
            : encode_switch_hd_rumble(high_hz > 0.0f ? high_hz : kSwitchMotorHighHz, amplitude(high),
                                      low_hz > 0.0f ? low_hz : kSwitchMotorLowHz, amplitude(low));
    return {side[0], side[1], side[2], side[3], side[0], side[1], side[2], side[3]};
}

}  // namespace galaxy::input::rumble
