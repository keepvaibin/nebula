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

// A stick (-1..1 each, after its own dead zone) as the Nunchuk's: per axis nothing up to 15/101 of the travel, all
// from 71/101, linear between; then no longer than 1. The game's stick thresholds are tuned to this response.
struct StickValue {
    float x = 0.0f;
    float y = 0.0f;
};
[[nodiscard]] StickValue nunchuk_stick(float x, float y) noexcept;
// The same from a Nunchuk's own counts away from its resting place (about 101 to the edge).
[[nodiscard]] StickValue nunchuk_stick_counts(float x, float y) noexcept;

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
