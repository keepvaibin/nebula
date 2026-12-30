#pragma once

// A player's controller as the game reads it (PlayerInput: nebula_game_api.h's NebulaInputSample), its pointer, stick
// and tilt, and the mouse pointer projection.

#include "galaxy/content_viewport.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace galaxy::input {

struct ButtonState {
    bool left = false;
    bool right = false;
    bool down = false;
    bool up = false;
    bool plus = false;
    bool two = false;
    bool one = false;
    bool b = false;
    bool a = false;
    bool minus = false;
    bool home = false;
    bool c = false;  // the Nunchuk's
    bool z = false;
};

// The buttons as nebula_game_api.h's NEBULA_BUTTON_* bits (the host checks the two agree).
enum : std::uint32_t {
    kButtonA = 1u << 0,
    kButtonB = 1u << 1,
    kButton1 = 1u << 2,
    kButton2 = 1u << 3,
    kButtonPlus = 1u << 4,
    kButtonMinus = 1u << 5,
    kButtonHome = 1u << 6,
    kButtonUp = 1u << 7,
    kButtonDown = 1u << 8,
    kButtonLeft = 1u << 9,
    kButtonRight = 1u << 10,
    kButtonC = 1u << 11,
    kButtonZ = 1u << 12,
};
[[nodiscard]] std::uint32_t button_bits(const ButtonState& buttons) noexcept;
// Adds `pressed`'s buttons to `into` as down (a press since the last read, P-075).
inline void add_presses(ButtonState& into, const ButtonState& pressed) noexcept {
    into.left |= pressed.left;
    into.right |= pressed.right;
    into.down |= pressed.down;
    into.up |= pressed.up;
    into.plus |= pressed.plus;
    into.two |= pressed.two;
    into.one |= pressed.one;
    into.b |= pressed.b;
    into.a |= pressed.a;
    into.minus |= pressed.minus;
    into.home |= pressed.home;
    into.c |= pressed.c;
    into.z |= pressed.z;
}

using Gravity = std::array<float, 3>;

// A tilt from the player's neutral, as a direction: how far it leans right, how far forward, and what is left upright;
// (0, 0, 1) at the neutral (nebula_game_api.h's NebulaInputSample::lean).
using Lean = std::array<float, 3>;

// One moment of a player's controller.
struct PlayerInput {
    ButtonState buttons{};
    // The Nunchuk stick after its response (nunchuk_stick), -1..1: right, up.
    float stick_x = 0.0f;
    float stick_y = 0.0f;
    // Where the player points, -1..1 across the picture (right, down), while pointer_on.
    bool pointer_on = false;
    float pointer_x = 0.0f;
    float pointer_y = 0.0f;
    // A real remote's measures of its pointer, only where has_roll and has_distance say so: its roll as the screen sees
    // it (a unit vector, (1, 0) level) and its distance from the screen (sensor bar units). No other device has them.
    bool has_roll = false;
    bool has_distance = false;
    float roll_x = 1.0f;
    float roll_y = 0.0f;
    float distance = 0.0f;
    // The main hand's tilt, and the sub hand's, in the game's terms (the driver's; a real remote's is made from its
    // acceleration when the game reads it, input/wiimote_lean.h).
    Lean lean{0.0f, 0.0f, 1.0f};
    Lean sub_lean{0.0f, 0.0f, 1.0f};
    // A real Wii Remote's acceleration in g, x out of its left side, y toward its expansion port, z out of its A face:
    // (0, 0, 1) for one lying still face up. The Nunchuk's in the same axes. Only the remote's driver reads them.
    Gravity gravity{0.0f, 0.0f, 1.0f};
    Gravity nunchuk_gravity{0.0f, 0.0f, 1.0f};
    // Shaken (a shake binding held, or a controller's motion shake).
    bool shake = false;
    bool nunchuk_shake = false;
};

// The pointer at (x, y) (clamped to the picture) while `active`, with no remote's measures.
void set_pointer(PlayerInput& input, float x, float y, bool active) noexcept;

// A stick as the game takes it: -1..1 each way, a circle whose edge is the Nunchuk's full reach (the owner, 11-19: a
// modern stick's full circle mapped onto it). A native stick arrives after its own radial dead zone (its scheme's), so
// this only keeps it inside the circle: one dead zone and one response on every platform (P-084).
struct StickValue {
    float x = 0.0f;
    float y = 0.0f;
};
[[nodiscard]] StickValue nunchuk_stick(float x, float y) noexcept;

// A real Nunchuk's stick calibration (its calibration block, bytes 8 to 13: x max, min, centre, then y): the reach each
// way from the centre. Without a block whose checksums pass, the nominal one.
struct NunchukStickCalibration {
    float centre[2] = {128.0f, 128.0f};
    float low[2] = {32.0f, 32.0f};    // the counts at full reach down and left
    float high[2] = {224.0f, 224.0f};  // and up and right
};
// The calibration a block holds, when its bytes are a stick's (min below centre below max); else none.
[[nodiscard]] bool nunchuk_stick_calibration(const std::uint8_t* block, NunchukStickCalibration& out) noexcept;
// A real Nunchuk's counts as the game's stick: away from the centre over the reach each way, one radial dead zone of
// kNunchukDeadZone of it, no longer than 1.
inline constexpr float kNunchukDeadZone = 15.0f / 96.0f;
[[nodiscard]] StickValue nunchuk_stick_counts(float x, float y, const NunchukStickCalibration& calibration) noexcept;

[[nodiscard]] float normalize_xinput_axis(
    std::int16_t raw,
    std::int16_t deadzone) noexcept;

// The picture inside the window client: letterbox and pillarbox pixels are
// not pointer coordinates.
using NativePointerViewport = galaxy::ContentViewport;

struct NativeMousePointerSample {
    // Not used by the projection, which follows the cursor over the content
    // viewport while the window is unfocused too.
    bool window_focused = false;
    bool absolute_valid = false;
    bool inside_client = false;
    int client_x = 0;
    int client_y = 0;
    int client_width = 0;
    int client_height = 0;
    NativePointerViewport viewport{};
    float fraction_x = 0.0f;  // the place past the whole pixel, 0 to 1 (a pen, a high-density screen)
    float fraction_y = 0.0f;
};

struct NativeMousePointerProjection {
    float x = 0.0f;
    float y = 0.0f;
    bool visible = false;
};

// One client-area cursor sample as pointer coordinates, -1..1 across the
// content viewport. A sample outside the client or the viewport is not
// visible; holding the pointer through a lost sample is the caller's choice.
// Follows Dusklight's menu pointer (CC0, src/dusk/menu_pointer.cpp).
[[nodiscard]] NativeMousePointerProjection project_native_mouse_pointer(
    const NativeMousePointerSample& sample) noexcept;

}  // namespace galaxy::input
