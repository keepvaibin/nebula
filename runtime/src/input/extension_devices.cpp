// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The controllers and the mouse a host extension plays (extension_devices.h).

#include "galaxy/input/extension_devices.h"

#include "galaxy/host_extension.h"
#include "galaxy/input/co_star.h"
#include "galaxy/input/stick_shape.h"

#include <algorithm>

namespace galaxy::host::controls {

namespace {

namespace in = galaxy::input;

bool g_mouse = false;  // the game thread's

in::ControlScheme scheme_of(std::uint32_t kind) noexcept {
    switch (kind) {
    case NEBULA_EXT_PAD_NINTENDO: return in::ControlScheme::SwitchPro;
    case NEBULA_EXT_PAD_PLAYSTATION: return in::ControlScheme::PlayStation;
    default: return in::ControlScheme::Xbox;
    }
}

// Player 2's motor to the extension that plays its controller, at each change; a controller that stops being player 2's is
// stilled first.
void give_player_two_motor() noexcept {
    static std::uint32_t device = 0u;  // 0: none
    static std::uint8_t strength = 0u;
    const CoStarRumble rumble = co_star_rumble();
    const std::uint32_t now = rumble.on && rumble.device.slot >= kExtensionSlot ? rumble.device.slot - kExtensionSlot : 0u;
    const std::uint8_t level = now != 0u ? rumble.level : std::uint8_t{0};
    if (now != device && strength != 0u) galaxy::extensions::pad_motor(device, 0u);
    if (now != 0u && (level != strength || now != device)) galaxy::extensions::pad_motor(now, level);
    device = now;
    strength = level;
}

}  // namespace

ExtensionDevices extension_devices(std::uint64_t frame, const in::ControlsConfig& config) {
    ExtensionDevices out;
    NebulaExtensionDevices given{};
    if (!galaxy::extensions::devices(NebulaExtensionFrame{frame}, given)) {
        g_mouse = false;
        return out;
    }
    give_player_two_motor();
    out.given = true;
    const std::size_t count = std::min<std::size_t>(given.pad_count, out.pads.size());
    for (std::size_t i = 0; i < count; ++i) {
        const NebulaExtensionPad& pad = given.pads[i];
        LivePad& live = out.pads[out.pad_count++];
        live.device_slot = kExtensionSlot + pad.number;
        live.sample.connected = true;
        live.sample.scheme = scheme_of(pad.kind);
        live.sample.buttons = pad.buttons;
        const in::SchemeTuning& tuning = config.tune(live.sample.scheme);
        const in::StickVector left = in::shape_stick(pad.left_x, pad.left_y, {tuning.stick_deadzone, tuning.stick_outer, tuning.stick_curve});
        const in::StickVector right = in::apply_radial_deadzone(pad.right_x, pad.right_y, tuning.pointer_deadzone);
        live.sample.axes = {left.x, left.y, right.x, right.y, pad.left_trigger, pad.right_trigger};
    }
    static PadArrivals arrivals;
    out.newest = arrivals.newest(out.live());
    out.mouse = given.has_mouse != 0u;
    out.pointer.polled = true;
    out.pointer.window_focused = true;
    if (out.mouse) {
        static float x = 0.0f;
        static float y = 0.0f;
        const bool on_picture = given.mouse_x >= -1.0f && given.mouse_x <= 1.0f && given.mouse_y >= -1.0f && given.mouse_y <= 1.0f;
        out.pointer.absolute_valid = true;
        out.pointer.inside_client = on_picture;
        out.pointer.raw_motion = given.mouse_x != x || given.mouse_y != y;
        x = given.mouse_x;
        y = given.mouse_y;
        out.pointer.projected = {x, y, on_picture};
        out.mouse_buttons = static_cast<std::uint8_t>(given.mouse_buttons & 0x1fu);
        out.pointer.left_button = (out.mouse_buttons & 1u) != 0u;
        out.pointer.right_button = (out.mouse_buttons & 2u) != 0u;
        out.pointer.deliver_buttons = on_picture;
    }
    g_mouse = out.mouse;
    return out;
}

bool extension_mouse_attached() noexcept {
    return g_mouse;
}

}  // namespace galaxy::host::controls
