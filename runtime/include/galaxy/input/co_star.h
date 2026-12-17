// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode (runtime_settings co_star): with two or more controllers connected, the one attached last is player 2.
// It aims a second pointer that collects Star Bits, and player 1 no longer hears it. Every host runs it the same way:
// update_co_star once per input sample, before player 1's input is made from the same pads; the game reads player 2
// through galaxy::host::native_game_co_star (host_input.h).
#pragma once

#include "galaxy/input/live_controls_engine.h"

#include <cstddef>
#include <span>
#include <vector>

namespace galaxy::host::controls {

// `pads`: this sample's controllers (entries not connected are skipped); `newest`: the index in `pads` of the
// controller attached last. With co-star mode on and two or more connected, player 2 is the controller that was player
// 2 while it stays connected, else the one attached last; its entry is cleared, so player 1's input no longer hears it.
// IN2: its pointer moves as player 1's does (the same response curve at its controller's pointer speed, the same y
// inversion and trigger level), and starts at the middle whenever player 2 begins (co-star turned on, another
// controller).
void update_co_star(std::span<LivePad> pads, std::size_t newest, const galaxy::input::ControlsConfig& config);
// In its place for a sample whose controllers are not read (another window in front) or are a binding row's: player 2
// gives nothing and keeps its controller and its pointer's place.
void rest_co_star() noexcept;

// The order the controllers came in, for a host whose list does not say it. Asked once for each sample that reads them.
class PadArrivals {
public:
    // The index in `pads` of the connected controller that came last (of several new at once, the last in the list);
    // pads.size() with none.
    [[nodiscard]] std::size_t newest(std::span<const LivePad> pads);

private:
    std::vector<galaxy::input::DeviceKey> order_;
};

// IN3: co-star mode with one controller and a mouse (player 1 on the controller, player 2 on the mouse). True while the
// setting is on, exactly one controller is connected, a mouse is attached and no menu of the host is open (the mouse is
// the menu's then); the host keeps the mouse out of player 1's controls (no pointer from it, its buttons out of the
// bindings) and hands it to update_co_star_mouse.
[[nodiscard]] bool co_star_takes_mouse(std::span<const LivePad> pads, bool mouse_attached, bool host_menu) noexcept;
// Player 2 from the mouse this sample, after update_co_star: its pointer where the cursor is on the picture (none while it
// is off the picture or the window is not in front), its left button A (Star Bits fly at the pointer) and its right
// button B. A mouse has no motor: player 2 has no vibration.
void update_co_star_mouse(const PointerSample& mouse) noexcept;

}  // namespace galaxy::host::controls

namespace galaxy::host {

// Player 2's vibration: the game's second channel (MR::setInputRumble channel 1) or a mod's, renewed with every input
// sample as player 1's is (native_game_rumble). Each host's controller output takes it with co_star_rumble.
void native_game_co_star_rumble(std::uint8_t level) noexcept;

// Player 2's controller as of the last update_co_star, for its vibration: `on` while somebody plays it; its vibration
// strength in percent (its controller's tuning: 0 with vibration off, rumble.h); the game's level for it (0..255).
struct CoStarRumble {
    bool on = false;
    galaxy::input::DeviceKey device{};
    std::uint8_t strength = 0;
    std::uint8_t level = 0;
};
[[nodiscard]] CoStarRumble co_star_rumble() noexcept;

}  // namespace galaxy::host
