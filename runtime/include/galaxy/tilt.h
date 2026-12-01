#pragma once

// Tilt sections (Star Ball, ray surfing): the game steers them by the player's
// lean from their neutral (NebulaInputSample::lean, read through
// MR::getMainTilt), so a controller without a motion sensor cannot play them
// unaided. While a section is active the lean comes from the tilt of the
// controller in use when it has motion sensors (Pro Controller, Pro
// Controller 2, a phone), or else from the Nunchuk stick (Xbox left stick,
// keyboard WASD); outside one it stays at the neutral. A real Wii Remote's
// driver reads its own accelerometer instead (input/wiimote_lean.h).
//
// The controller's normal hold (captured when the section starts, or with the
// recenter button) is the neutral.

#include "galaxy/native_input.h"

#include <array>
#include <cstdint>

namespace galaxy::input::tilt {

enum class Section : std::uint8_t { None, StarBall, Ray };
[[nodiscard]] const char* section_name(Section section) noexcept;
// The section the game names (NEBULA_CONTEXT_TILT_SECTION's value: 0 none, 1 the Star Ball, 2 a Ray).
[[nodiscard]] constexpr Section section_of(std::uint32_t value) noexcept {
    return value == 1u ? Section::StarBall : value == 2u ? Section::Ray : Section::None;
}

using Vec3 = std::array<float, 3>;

// The rotation that takes `neutral_up` to (0, 1, 0), applied to `up`: the
// controller's tilt relative to its neutral hold, as if the neutral were
// flat (SDL frame: +X right, +Y out of the face, +Z toward the player).
[[nodiscard]] Vec3 relative_up(const Vec3& up, const Vec3& neutral_up) noexcept;

// A virtual controller tilted from flat by `roll` (right side down positive)
// and `pitch` (far edge down positive), in degrees.
[[nodiscard]] Vec3 up_from_angles(float roll_degrees, float pitch_degrees) noexcept;

// Stick (x right, y up = forward, -1..1) to the tilt it stands for in a
// section: Star Ball full deflection = 25 degrees (the steering's full range),
// ray full deflection = 50 degrees of twist.
inline constexpr float kStarBallStickDegrees = 25.0f;
inline constexpr float kRayStickDegrees = 50.0f;
[[nodiscard]] Vec3 up_from_stick(Section section, float x, float y) noexcept;

// A relative up vector as the game's lean: how far it leans right, how far forward, and what is left upright.
[[nodiscard]] Lean lean_from_up(const Vec3& relative) noexcept;

// Section state: captures the neutral when a section starts (or on
// recenter) and produces the lean per sample.
struct Tilt {
    Section section = Section::None;
    Vec3 neutral{0.0f, 1.0f, 0.0f};
    bool neutral_valid = false;
    // Inputs: the active section, the up vector of the controller in use when
    // it has motion sensors (then only its tilt steers), the Nunchuk stick
    // (steers otherwise), whether the recenter button was pressed this
    // sample. Inactive outside a section (the caller keeps the neutral).
    struct Output {
        bool active = false;
        bool from_stick = false;
        Lean lean{0.0f, 0.0f, 1.0f};
    };
    Output update(Section active, const Vec3* controller_up, float stick_x, float stick_y,
                  bool recenter) noexcept;
};
// A stick counts as steering above this deflection.
inline constexpr float kStickSteer = 0.15f;

}  // namespace galaxy::input::tilt
