// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The controllers and the mouse a host extension plays (nebula_host_extension.h `devices`), as each host's input sample
// takes them in place of the ones attached: a test plugs controllers in and out, plays two at once and moves a mouse on
// any machine, whatever is attached to it and whatever window is in front, on the path a player's own take.
#pragma once

#include "galaxy/input/live_controls_engine.h"
#include "galaxy/input_bindings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace galaxy::host::controls {

// An extension's controllers are at these slots, past every real one, so no host drives a motor of its own for them.
inline constexpr std::uint32_t kExtensionSlot = 0x100u;

struct ExtensionDevices {
    bool given = false;  // an extension gives the devices; without one the rest says nothing
    std::array<LivePad, 4> pads{};
    std::size_t pad_count = 0;
    std::size_t newest = 0;      // the controller plugged in last
    bool mouse = false;          // a mouse is attached
    PointerSample pointer{};     // where it points, its buttons down
    std::uint8_t mouse_buttons = 0;  // the same, a bit per MouseButton
    [[nodiscard]] std::span<LivePad> live() noexcept { return {pads.data(), pad_count}; }
};
// The game thread's, once a sample at game frame `frame`: the devices given now, their sticks shaped by `config` as a real
// controller's. It also hands the extension player 2's motor (co_star_rumble) at each change.
[[nodiscard]] ExtensionDevices extension_devices(std::uint64_t frame, const galaxy::input::ControlsConfig& config);
// Whether the extension's mouse is attached at the last sample (a CoStarMouseOffer's question).
[[nodiscard]] bool extension_mouse_attached() noexcept;

}  // namespace galaxy::host::controls
